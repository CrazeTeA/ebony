#include "PreviewPanel.hpp"
#include "Icons.hpp"
#include "SyntaxHighlighter.hpp"
#include "Theme.hpp"
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QHideEvent>
#include <QImage>
#include <QImageReader>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QMovie>
#include <QPaintEvent>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QProcess>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSet>
#include <QShortcut>
#include <QShowEvent>
#include <QStackedWidget>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtConcurrent>
#include <algorithm>
#include <cmath>
#ifdef MANGO_HAS_PDF
#include <QPdfDocument>
#endif

namespace {
using R = PreviewResult;
constexpr int kRoleKind = Qt::UserRole;
constexpr int kRoleSize = Qt::UserRole + 1;
constexpr qint64 kTextLimit = qint64{64} * 1024;
constexpr double kMaxZoom = 16.0;

R makeMessage(const QString &text, const QString &caption = QString()) {
  R r;
  r.type = R::Type::Message;
  r.text = text;
  r.caption = caption;
  return r;
}

QSet<QString> makeSet(const QString &list) {
  const QStringList parts = list.split(QLatin1Char(' '), Qt::SkipEmptyParts);
  return QSet<QString>(parts.begin(), parts.end());
}

QStringList latin(std::initializer_list<const char *> v) {
  QStringList l;
  for (const char *s : v) {
    l << QString::fromLatin1(s);
  }
  return l;
}

QString formatDuration(double seconds) {
  const qint64 s = static_cast<qint64>(seconds);
  const qint64 h = s / 3600;
  const qint64 m = (s % 3600) / 60;
  const qint64 sec = s % 60;
  if (h > 0) {
    return QStringLiteral("%1:%2:%3").arg(h).arg(m, 2, 10, QLatin1Char('0')).arg(sec, 2, 10, QLatin1Char('0'));
  }
  return QStringLiteral("%1:%2").arg(m).arg(sec, 2, 10, QLatin1Char('0'));
}

bool runProcess(const QString &program, const QStringList &args, int timeoutMs, QByteArray &out) {
  QProcess p;
  p.start(program, args);
  if (!p.waitForStarted(2000)) {
    return false; // программы нет в системе
  }
  if (!p.waitForFinished(timeoutMs)) {
    p.kill();
    p.waitForFinished(500);
    return false;
  }
  if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
    return false;
  }
  out = p.readAllStandardOutput();
  return true;
}

R folderPreview(const QString &path) {
  constexpr int kMax = 2000;
  R r;
  r.type = R::Type::Folder;
  QDirIterator it(path, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
  bool truncated = false;
  while (it.hasNext()) {
    it.next();
    if (r.entries.size() >= kMax) {
      truncated = true;
      break;
    }
    const QFileInfo fi = it.fileInfo();
    r.entries.push_back({fi.fileName(), fi.isDir(), fi.isDir() ? qint64{-1} : fi.size()});
  }
  if (r.entries.isEmpty()) {
    return makeMessage(QStringLiteral("Папка пуста"));
  }
  // Сначала папки, затем файлы; внутри групп по имени без учёта регистра.
  std::sort(r.entries.begin(), r.entries.end(), [](const PreviewEntry &a, const PreviewEntry &b) {
    if (a.dir != b.dir) {
      return a.dir;
    }
    return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
  });
  QString n = QString::number(r.entries.size());
  if (truncated) {
    n += QLatin1Char('+');
  }
  r.caption = QStringLiteral("Элементов: %1").arg(n);
  return r;
}

R imagePreview(const QString &path, const QFileInfo &fi) {
  constexpr int kMaxDim = 3000; // выше разрешение = чётче при зуме
  const QString sfx = fi.suffix().toLower();
  QImageReader reader(path);
  reader.setAutoTransform(true);
  // Анимацию играет QMovie в исходном размере, поэтому первый кадр не уменьшаем.
  const bool animated = (sfx == QLatin1String("gif") || sfx == QLatin1String("webp") ||
                         sfx == QLatin1String("apng")) &&
                        reader.supportsAnimation() && fi.size() < qint64{100} * 1000 * 1000;
  QSize orig = reader.size();
  if (!animated && orig.isValid() && (orig.width() > kMaxDim || orig.height() > kMaxDim)) {
    reader.setScaledSize(orig.scaled(kMaxDim, kMaxDim, Qt::KeepAspectRatio)); // декод сразу в малом размере
  }
  const QImage img = reader.read();
  if (img.isNull()) {
    return makeMessage(QStringLiteral("Не удалось открыть изображение"), reader.errorString());
  }
  if (!orig.isValid()) {
    orig = img.size();
  }
  R r;
  r.type = R::Type::Image;
  r.image = img;
  r.origSize = orig;
  r.caption = QStringLiteral("%1×%2 · %3").arg(orig.width()).arg(orig.height()).arg(mango::format::size(fi.size()));
  if (animated) {
    r.animPath = path;
    r.caption += QStringLiteral(" · анимация");
  }
  return r;
}

R videoPreview(const QString &path, const QFileInfo &fi) {
  QByteArray durOut;
  double seconds = 0.0;
  if (runProcess(QStringLiteral("ffprobe"),
                 latin({"-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0"}) << path, 4000,
                 durOut)) {
    seconds = durOut.trimmed().toDouble();
  }
  QString info = fi.suffix().toUpper();
  if (seconds > 0.0) {
    info += QStringLiteral(" · ") + formatDuration(seconds);
  }
  const QString seek = QString::number(seconds > 0.0 ? seconds * 0.1 : 0.0, 'f', 2);
  QByteArray png;
  const QStringList args = latin({"-nostdin", "-v", "error", "-ss"}) << seek << latin({"-i"}) << path
                           << latin({"-frames:v", "1", "-vf", "scale=960:-2", "-f", "image2pipe", "-vcodec", "png", "-"});
  if (!runProcess(QStringLiteral("ffmpeg"), args, 10000, png)) {
    return makeMessage(QStringLiteral("Для превью видео нужен ffmpeg"), info);
  }
  const QImage img = QImage::fromData(png, "PNG");
  if (img.isNull()) {
    return makeMessage(QStringLiteral("Не удалось получить кадр"), info);
  }
  R r;
  r.type = R::Type::Image;
  r.image = img;
  r.origSize = img.size();
  r.caption = info;
  return r;
}

// ---- архивы: листинг через bsdtar (libarchive) или 7z, без распаковки ----

// bsdtar -tvf: "-rw-r--r-- 0 user group 1234 Jan 1 12:00 name" (для симлинков "name -> target")
bool parseBsdtar(const QString &line, PreviewEntry &e) {
  static const QRegularExpression re(QStringLiteral(
      R"(^([-dlbcps])[-rwxsStT]{9}[.+@]?\s+\d+\s+\S+\s+\S+\s+(\d+)\s+\w{3}\s+\d+\s+(?:\d{4}|\d{2}:\d{2})\s+(.+)$)"));
  const QRegularExpressionMatch m = re.match(line);
  if (!m.hasMatch()) {
    return false;
  }
  QString name = m.captured(3);
  if (m.captured(1) == QLatin1String("l")) {
    name = name.section(QStringLiteral(" -> "), 0, 0);
  }
  e.dir = m.captured(1) == QLatin1String("d") || name.endsWith(QLatin1Char('/'));
  while (name.endsWith(QLatin1Char('/'))) {
    name.chop(1);
  }
  e.name = name;
  e.size = e.dir ? qint64{-1} : m.captured(2).toLongLong();
  return !e.name.isEmpty();
}

// 7z l -ba: колонки фиксированной ширины: дата(0), время(11), атрибуты(20), размер(26), имя(53)
bool parse7z(const QString &line, PreviewEntry &e) {
  if (line.size() < 54 || line[4] != QLatin1Char('-') || line[7] != QLatin1Char('-')) {
    return false;
  }
  e.dir = line.mid(20, 5).startsWith(QLatin1Char('D'));
  e.name = line.mid(53).trimmed();
  e.size = e.dir ? qint64{-1} : line.mid(26, 12).trimmed().toLongLong();
  return !e.name.isEmpty();
}

// Читает вывод построчно и останавливается после kMax записей: огромные архивы не вешают превью.
bool listWith(const QString &prog, const QStringList &args, bool sevenZip, R &r, bool &truncated) {
  constexpr int kMax = 2000;
  QProcess p;
  p.start(prog, args);
  if (!p.waitForStarted(2000)) {
    return false;
  }
  p.closeWriteChannel(); // чтобы запрос пароля не повис в ожидании ввода
  QElapsedTimer timer;
  timer.start();
  while ((p.state() != QProcess::NotRunning || p.canReadLine()) && timer.elapsed() < 10000) {
    if (!p.canReadLine() && !p.waitForReadyRead(500)) {
      continue;
    }
    QString line = QString::fromUtf8(p.readLine());
    line.remove(QLatin1Char('\n')).remove(QLatin1Char('\r'));
    PreviewEntry e;
    if (sevenZip ? parse7z(line, e) : parseBsdtar(line, e)) {
      if (r.entries.size() >= kMax) {
        truncated = true;
        break;
      }
      r.entries.push_back(e);
    }
  }
  p.kill();
  p.waitForFinished(500);
  return !r.entries.isEmpty();
}

R archivePreview(const QString &path, const QFileInfo &fi) {
  R r;
  r.type = R::Type::Folder; // тот же список с иконками, что и для папок
  bool truncated = false;
  bool ok = listWith(QStringLiteral("bsdtar"), latin({"-tvf"}) << path, false, r, truncated);
  if (!ok) {
    for (const char *bin : {"7z", "7zz", "7za"}) {
      r.entries.clear();
      truncated = false;
      if (listWith(QString::fromLatin1(bin), latin({"l", "-ba"}) << path, true, r, truncated)) {
        ok = true;
        break;
      }
    }
  }
  const QString size = mango::format::size(fi.size());
  if (!ok) {
    return makeMessage(QStringLiteral("Для превью архивов нужен bsdtar или 7z"), size);
  }
  qint64 unpacked = 0;
  for (const PreviewEntry &e : r.entries) {
    unpacked += std::max<qint64>(e.size, 0);
  }
  QString n = QString::number(r.entries.size());
  if (truncated) {
    n += QLatin1Char('+');
  }
  r.caption = QStringLiteral("%1 · элементов: %2 · распаковано %3 · архив %4")
                  .arg(fi.suffix().toUpper(), n, mango::format::size(unpacked), size);
  return r;
}

#ifdef MANGO_HAS_PDF
R pdfPreview(const QString &path, const QFileInfo &fi) {
  QPdfDocument doc; // создаётся в рабочем потоке: свой thread affinity
  doc.load(path);
  if (doc.status() != QPdfDocument::Status::Ready || doc.pageCount() < 1) {
    return makeMessage(QStringLiteral("Не удалось открыть PDF"));
  }
  const QSizeF pt = doc.pagePointSize(0);
  constexpr int kWidth = 1600;
  const double scale = kWidth / std::max(1.0, pt.width());
  const QSize px(kWidth, std::max(1, static_cast<int>(pt.height() * scale)));
  const QImage img = doc.render(0, px);
  if (img.isNull()) {
    return makeMessage(QStringLiteral("Не удалось отрисовать PDF"));
  }
  R r;
  r.type = R::Type::Image;
  r.image = img;
  r.origSize = img.size();
  r.caption = QStringLiteral("PDF · страниц: %1 · %2").arg(doc.pageCount()).arg(mango::format::size(fi.size()));
  return r;
}
#endif

R textPreview(const QString &path, const QFileInfo &fi) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) {
    return makeMessage(QStringLiteral("Нет доступа"));
  }
  if (fi.size() == 0) {
    return makeMessage(QStringLiteral("Пустой файл"));
  }
  const QByteArray head = f.read(kTextLimit);
  QString info = mango::format::size(fi.size());
  if (head.contains('\0')) {
    return makeMessage(QStringLiteral("Бинарный файл"), info);
  }
  if (fi.size() > kTextLimit) {
    info += QStringLiteral(" · показаны первые 64 kB");
  }
  R r;
  r.type = R::Type::Text;
  r.path = path; // по нему apply() выберет язык подсветки
  r.text = QString::fromUtf8(head);
  r.caption = info;
  return r;
}

// Выполняется в пуле потоков. GUI не трогает.
R buildPreview(const QString &path) {
  if (path.isEmpty()) {
    return R{};
  }
  const QFileInfo fi(path);
  if (fi.isDir()) {
    return fi.isReadable() ? folderPreview(path) : makeMessage(QStringLiteral("Нет доступа"));
  }
  if (!fi.isFile()) {
    return R{};
  }
  static const QSet<QString> images = makeSet(QStringLiteral("png jpg jpeg gif bmp webp svg ico tif tiff avif"));
  static const QSet<QString> videos = makeSet(QStringLiteral("mp4 mkv webm avi mov m4v wmv flv"));
  static const QSet<QString> archives = makeSet(QStringLiteral("zip tar tgz txz tbz2 tzst 7z rar iso cab jar apk cbz whl"));
  const QString suffix = fi.suffix().toLower();
  if (images.contains(suffix)) {
    return fi.size() > qint64{200} * 1000 * 1000 ? makeMessage(QStringLiteral("Изображение слишком большое"))
                                                  : imagePreview(path, fi);
  }
  if (videos.contains(suffix)) {
    return videoPreview(path, fi);
  }
  if (archives.contains(suffix) || fi.fileName().toLower().contains(QLatin1String(".tar."))) {
    return archivePreview(path, fi); // zip, tar.gz/xz/zst, 7z, rar, iso...
  }
  if (suffix == QLatin1String("pdf")) {
#ifdef MANGO_HAS_PDF
    return pdfPreview(path, fi);
#else
    return makeMessage(QStringLiteral("Превью PDF недоступно (нет Qt6 Pdf)"), mango::format::size(fi.size()));
#endif
  }
  return textPreview(path, fi);
}

class PreviewFolderDelegate : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  QSize sizeHint(const QStyleOptionViewItem &o, const QModelIndex &) const override {
    return {o.rect.width(), 26};
  }

  void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &idx) const override {
    using namespace mango::theme;
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QRect r = o.rect.adjusted(2, 1, -2, -1);
    if ((o.state & QStyle::State_MouseOver) != 0) {
      p->setPen(Qt::NoPen);
      p->setBrush(elevated);
      p->drawRoundedRect(r, metrics::radiusSmall, metrics::radiusSmall);
    }
    const auto kind = static_cast<mango::icons::Kind>(idx.data(kRoleKind).toInt());
    const QRect icr(r.left() + 6, r.center().y() - 8, 16, 16);
    mango::icons::paint(p, kind, icr);
    int right = r.right() - 6;
    const qint64 size = idx.data(kRoleSize).toLongLong();
    if (size >= 0) {
      const QString s = mango::format::size(size);
      const int w = p->fontMetrics().horizontalAdvance(s);
      p->setPen(textDim);
      p->drawText(QRect(right - w, r.top(), w, r.height()), Qt::AlignVCenter | Qt::AlignRight, s);
      right -= w + 8;
    }
    p->setPen(kind == mango::icons::Kind::Folder ? accent : text);
    const QRect tr(icr.right() + 8, r.top(), right - icr.right() - 8, r.height());
    p->drawText(tr, Qt::AlignVCenter,
                p->fontMetrics().elidedText(idx.data().toString(), Qt::ElideMiddle, tr.width()));
    p->restore();
  }
};
} // namespace

// ---------- ImageView ----------

ImageView::ImageView(QWidget *parent) : QWidget(parent) {
  setFocusPolicy(Qt::ClickFocus);
  setMinimumSize(1, 1);
  setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
}

// «По размеру»: вписываем в виджет, но маленькие картинки не растягиваем выше 100%.
double ImageView::fitScale() const {
  if (pix_.isNull() || width() <= 0 || height() <= 0) {
    return 1.0;
  }
  return std::min({1.0, static_cast<double>(width()) / pix_.width(), static_cast<double>(height()) / pix_.height()});
}

void ImageView::applyFit() {
  scale_ = fitScale();
  fit_ = true;
  offset_ = QPointF(0, 0);
  clampOffset();
}

// Картинка меньше виджета — по центру; больше — не даём уехать за края.
void ImageView::clampOffset() {
  const double sw = pix_.width() * scale_;
  const double sh = pix_.height() * scale_;
  offset_.setX(sw <= width() ? (width() - sw) / 2.0 : std::clamp(offset_.x(), width() - sw, 0.0));
  offset_.setY(sh <= height() ? (height() - sh) / 2.0 : std::clamp(offset_.y(), height() - sh, 0.0));
}

void ImageView::setImage(const QPixmap &pix, const QSize &logicalSize) {
  pix_ = pix;
  logical_ = logicalSize.isValid() ? logicalSize : pix.size();
  applyFit();
  update();
  emitZoom();
}

// Кадр анимации: меняем только пиксели. Если размер кадра изменился — вписываем заново.
void ImageView::setFrame(const QPixmap &pix) {
  if (pix.isNull()) {
    return;
  }
  const bool sameSize = pix.size() == pix_.size();
  pix_ = pix;
  if (!sameSize) {
    logical_ = pix.size();
    applyFit();
    emitZoom();
  }
  update();
}

// Зум вокруг точки anchor: точка под курсором остаётся на месте.
void ImageView::zoomAt(const QPointF &anchor, double factor) {
  if (pix_.isNull()) {
    return;
  }
  const double fit = fitScale();
  const double target = std::clamp(scale_ * factor, fit, kMaxZoom);
  if (target <= fit * 1.0001) {
    applyFit();
  } else {
    offset_ = anchor - (anchor - offset_) * (target / scale_);
    scale_ = target;
    fit_ = false;
    clampOffset();
  }
  update();
  emitZoom();
}

void ImageView::zoomIn() { zoomAt(QPointF(width() / 2.0, height() / 2.0), 1.25); }
void ImageView::zoomOut() { zoomAt(QPointF(width() / 2.0, height() / 2.0), 0.8); }
void ImageView::zoomFit() {
  applyFit();
  update();
  emitZoom();
}

void ImageView::emitZoom() {
  const int pct = (pix_.isNull() || logical_.width() <= 0)
                      ? 100
                      : qRound(scale_ * pix_.width() / logical_.width() * 100.0);
  setCursor(fit_ ? Qt::ArrowCursor : Qt::OpenHandCursor);
  emit zoomChanged(pct, fit_);
}

void ImageView::paintEvent(QPaintEvent *) {
  if (pix_.isNull()) {
    return;
  }
  QPainter p(this);
  p.setRenderHint(QPainter::SmoothPixmapTransform);
  p.drawPixmap(QRectF(offset_, QSizeF(pix_.width() * scale_, pix_.height() * scale_)), pix_,
               QRectF(pix_.rect()));
}

void ImageView::wheelEvent(QWheelEvent *e) {
  zoomAt(e->position(), std::pow(1.0015, e->angleDelta().y()));
  e->accept();
}

void ImageView::mousePressEvent(QMouseEvent *e) {
  if (e->button() == Qt::LeftButton) {
    dragging_ = true;
    dragStart_ = e->position().toPoint();
    dragOffset_ = offset_;
    if (!fit_) {
      setCursor(Qt::ClosedHandCursor);
    }
  }
}

void ImageView::mouseMoveEvent(QMouseEvent *e) {
  if (dragging_ && !fit_) {
    offset_ = dragOffset_ + QPointF(e->position().toPoint() - dragStart_);
    clampOffset();
    update();
  }
}

void ImageView::mouseReleaseEvent(QMouseEvent *) {
  dragging_ = false;
  setCursor(fit_ ? Qt::ArrowCursor : Qt::OpenHandCursor);
}

void ImageView::mouseDoubleClickEvent(QMouseEvent *e) {
  if (fit_) {
    zoomAt(e->position(), std::max(1.0, fitScale() * 2.0) / scale_);
  } else {
    zoomFit();
  }
}

void ImageView::resizeEvent(QResizeEvent *) {
  if (fit_) {
    applyFit();
  } else {
    clampOffset();
  }
  emitZoom();
}

void ImageView::keyPressEvent(QKeyEvent *e) {
  switch (e->key()) {
  case Qt::Key_Plus:
  case Qt::Key_Equal: zoomIn(); break;
  case Qt::Key_Minus: zoomOut(); break;
  case Qt::Key_0: zoomFit(); break;
  default: QWidget::keyPressEvent(e);
  }
}

// ---------- PreviewPanel ----------

PreviewPanel::PreviewPanel(QWidget *parent) : QFrame(parent) {
  setObjectName(QStringLiteral("Preview"));

  message_ = new QLabel(tr("Выберите файл для предпросмотра"));
  message_->setObjectName(QStringLiteral("PreviewMessage"));
  message_->setAlignment(Qt::AlignCenter);
  message_->setWordWrap(true);

  text_ = new QPlainTextEdit;
  text_->setReadOnly(true);
  text_->setFont(QFont(QStringLiteral("monospace")));
  text_->setLineWrapMode(QPlainTextEdit::NoWrap);
  hl_ = new SyntaxHighlighter(text_->document()); // подсветка кода в текстовом превью

  imageView_ = new ImageView;

  folder_ = new QListWidget;
  folder_->setItemDelegate(new PreviewFolderDelegate(folder_));
  folder_->setSelectionMode(QAbstractItemView::NoSelection);
  folder_->setFocusPolicy(Qt::NoFocus);
  folder_->setMouseTracking(true);
  folder_->setUniformItemSizes(true);

  stack_ = new QStackedWidget;
  stack_->addWidget(message_);
  stack_->addWidget(text_);
  stack_->addWidget(imageView_);
  stack_->addWidget(folder_);

  caption_ = new QLabel;
  caption_->setObjectName(QStringLiteral("PreviewCaption"));
  caption_->setMinimumWidth(0);
  caption_->setWordWrap(true);

  auto *l = new QVBoxLayout(this);
  l->setContentsMargins(4, 4, 4, 4);
  l->setSpacing(4);
  l->addWidget(stack_, 1);
  l->addWidget(caption_);

  // Масштаб в подписи под превью.
  connect(imageView_, &ImageView::zoomChanged, this, [this](int percent, bool fit) {
    QString z = QString::number(percent) + QLatin1Char('%');
    if (fit) {
      z += tr(" (по размеру)");
    }
    caption_->setText(baseCaption_.isEmpty() ? z : baseCaption_ + QStringLiteral(" · ") + z);
  });

  // Зум с клавиатуры из любого места окна: Ctrl++, Ctrl+-, Ctrl+0.
  const auto bind = [this](const QKeySequence &k, void (PreviewPanel::*fn)()) {
    auto *s = new QShortcut(k, this);
    s->setContext(Qt::ApplicationShortcut);
    connect(s, &QShortcut::activated, this, fn);
  };
  bind(QKeySequence(Qt::CTRL | Qt::Key_Plus), &PreviewPanel::zoomIn);
  bind(QKeySequence(Qt::CTRL | Qt::Key_Equal), &PreviewPanel::zoomIn);
  bind(QKeySequence(Qt::CTRL | Qt::Key_Minus), &PreviewPanel::zoomOut);
  bind(QKeySequence(Qt::CTRL | Qt::Key_0), &PreviewPanel::zoomFit);

  debounce_ = new QTimer(this);
  debounce_->setSingleShot(true);
  debounce_->setInterval(120);
  connect(debounce_, &QTimer::timeout, this,
          [this] { watcher_.setFuture(QtConcurrent::run(buildPreview, pendingPath_)); });
  connect(&watcher_, &QFutureWatcher<PreviewResult>::finished, this, [this] { apply(watcher_.result()); });
}

bool PreviewPanel::imageShown() const { return stack_->currentWidget() == imageView_; }

void PreviewPanel::zoomIn() {
  if (imageShown()) {
    imageView_->zoomIn();
  }
}

void PreviewPanel::zoomOut() {
  if (imageShown()) {
    imageView_->zoomOut();
  }
}

void PreviewPanel::zoomFit() {
  if (imageShown()) {
    imageView_->zoomFit();
  }
}

// Невидимая панель не гоняет анимацию впустую.
void PreviewPanel::hideEvent(QHideEvent *e) {
  QFrame::hideEvent(e);
  if (movie_ != nullptr) {
    movie_->setPaused(true);
  }
}

void PreviewPanel::showEvent(QShowEvent *e) {
  QFrame::showEvent(e);
  if (movie_ != nullptr) {
    movie_->setPaused(false);
  }
}

void PreviewPanel::stopMovie() {
  if (movie_ != nullptr) {
    movie_->stop();
    movie_->deleteLater();
    movie_ = nullptr;
  }
}

// Воспроизведение GIF/WebP/APNG: кадры из QMovie подменяют пиксели в ImageView,
// поэтому зум и положение картинки не сбрасываются. Небольшие файлы кэшируются целиком.
void PreviewPanel::startMovie(const QString &path) {
  auto *m = new QMovie(path, QByteArray(), this);
  if (!m->isValid()) {
    m->deleteLater();
    return; // остаётся статичный первый кадр
  }
  m->setCacheMode(QFileInfo(path).size() < qint64{20} * 1000 * 1000 ? QMovie::CacheAll : QMovie::CacheNone);
  connect(m, &QMovie::frameChanged, this, [this, m] { imageView_->setFrame(m->currentPixmap()); });
  movie_ = m;
  m->start();
}

void PreviewPanel::showPath(const QString &path) {
  if (path == currentPath_) {
    return;
  }
  currentPath_ = path;
  pendingPath_ = path;
  debounce_->start();
}

void PreviewPanel::apply(const PreviewResult &r) {
  stopMovie();
  baseCaption_ = r.caption;
  caption_->setText(r.caption);
  switch (r.type) {
  case PreviewResult::Type::Empty:
    message_->setText(tr("Выберите файл для предпросмотра"));
    stack_->setCurrentWidget(message_);
    break;
  case PreviewResult::Type::Message:
    message_->setText(r.text);
    stack_->setCurrentWidget(message_);
    break;
  case PreviewResult::Type::Text:
    hl_->setLanguageForFile(r.path, false); // до setPlainText: подсветка запустится сама
    text_->setPlainText(r.text);
    stack_->setCurrentWidget(text_);
    break;
  case PreviewResult::Type::Image:
    stack_->setCurrentWidget(imageView_);
    imageView_->setImage(QPixmap::fromImage(r.image), r.origSize); // emit zoomChanged обновит подпись
    if (!r.animPath.isEmpty()) {
      startMovie(r.animPath);
    }
    break;
  case PreviewResult::Type::Folder:
    folder_->clear();
    for (const PreviewEntry &e : r.entries) {
      auto *it = new QListWidgetItem(e.name);
      const auto kind = e.dir ? mango::icons::Kind::Folder
                              : mango::icons::kindForSuffix(QFileInfo(e.name).suffix().toLower());
      it->setData(kRoleKind, static_cast<int>(kind));
      it->setData(kRoleSize, e.size);
      it->setFlags(Qt::ItemIsEnabled);
      folder_->addItem(it);
    }
    stack_->setCurrentWidget(folder_);
    break;
  }
}