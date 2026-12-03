#include "PickerDialog.hpp"
#include "Archive.hpp"
#include "FileSystemPane.hpp"
#include "Sidebar.hpp"
#include "Theme.hpp"
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeDatabase>
#include <QMimeType>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QVBoxLayout>

namespace {
// The patterns of a filter: globs as they are, MIME types through the MIME database ("image/*" = all images).
QStringList globsOf(const PickerFilter &f) {
  static const QMimeDatabase db;
  QStringList g;
  for (const PickerRule &r : f.rules) {
    if (r.type == 0) {
      g << r.pattern;
    } else if (r.pattern == QLatin1String("*/*")) {
      g << QStringLiteral("*");
    } else if (r.pattern.endsWith(QLatin1String("/*"))) {
      const QString prefix = r.pattern.chopped(1); // "image/"
      for (const QMimeType &t : db.allMimeTypes()) {
        if (t.name().startsWith(prefix)) {
          g += t.globPatterns();
        }
      }
    } else {
      const QMimeType t = db.mimeTypeForName(r.pattern);
      if (t.isValid()) {
        g += t.globPatterns();
      }
    }
  }
  g.removeDuplicates();
  return g;
}
} // namespace

PickerDialog::PickerDialog(const PickerOptions &o, QWidget *parent) : QDialog(parent), o_(o) {
  using mango::icons::Kind;
  const bool save = o.kind != PickerOptions::Kind::Open;
  setStyleSheet(mango::theme::styleSheet()); // a separate window: it does not get the style of the main window
  setWindowTitle(o.title.isEmpty() ? (save ? tr("Save") : tr("Open")) : o.title);
  resize(1000, 640);

  QString label = o.acceptLabel;
  label.remove(QLatin1Char('_')); // a mnemonic of the portal ("_Open")
  if (label.isEmpty()) {
    label = save ? tr("Save") : (o.directory ? tr("Select") : tr("Open"));
  }

  // The header: Cancel, the name (or the title), the accept button.
  auto *cancel = new QPushButton(tr("Cancel"));
  accept_ = new QPushButton(label);
  accept_->setObjectName(QStringLiteral("BannerAccept")); // the accent button of the theme
  cancel->setAutoDefault(false);
  accept_->setAutoDefault(false);
  auto *head = new QHBoxLayout;
  head->addWidget(cancel);
  if (o.kind == PickerOptions::Kind::Save) {
    name_ = new QLineEdit(o.currentName);
    auto *cap = new QLabel(tr("Name"));
    cap->setStyleSheet(QStringLiteral("color:%1;").arg(mango::theme::textDim.name()));
    head->addSpacing(8);
    head->addWidget(cap);
    head->addWidget(name_, 1);
    connect(name_, &QLineEdit::textChanged, this, &PickerDialog::updateAccept);
    connect(name_, &QLineEdit::returnPressed, this, &PickerDialog::submit);
  } else {
    const QString text = o.kind == PickerOptions::Kind::SaveFiles ? tr("Choose a folder for %1 files").arg(o.fileNames.size())
                                                                  : (o.title.isEmpty() ? label : o.title);
    auto *title = new QLabel(text);
    title->setAlignment(Qt::AlignCenter);
    head->addWidget(title, 1);
  }
  head->addWidget(accept_);

  // The places on the left.
  sidebar_ = new Sidebar;
  sidebar_->setFixedWidth(190);
  sidebar_->addSection(tr("Places"));
  const auto place = [this](QStandardPaths::StandardLocation loc, const QString &name, Kind kind) {
    const QString p = QStandardPaths::writableLocation(loc);
    if (!p.isEmpty() && QFileInfo::exists(p)) {
      sidebar_->addPlace(name, p, kind);
    }
  };
  place(QStandardPaths::HomeLocation, QStandardPaths::displayName(QStandardPaths::HomeLocation), Kind::Home);
  place(QStandardPaths::DocumentsLocation, QStandardPaths::displayName(QStandardPaths::DocumentsLocation), Kind::Documents);
  place(QStandardPaths::DownloadLocation, QStandardPaths::displayName(QStandardPaths::DownloadLocation), Kind::Downloads);
  place(QStandardPaths::PicturesLocation, QStandardPaths::displayName(QStandardPaths::PicturesLocation), Kind::Pictures);
  place(QStandardPaths::MusicLocation, QStandardPaths::displayName(QStandardPaths::MusicLocation), Kind::Music);
  place(QStandardPaths::MoviesLocation, tr("Videos"), Kind::Videos);
  QStringList marks;
  for (const QString &b : QSettings().value(QStringLiteral("bookmarks")).toStringList()) {
    if (QFileInfo(b).isDir()) {
      marks << b;
    }
  }
  if (!marks.isEmpty()) {
    sidebar_->addSection(tr("Bookmarks"));
    for (const QString &b : std::as_const(marks)) {
      sidebar_->addPlace(QFileInfo(b).fileName().isEmpty() ? b : QFileInfo(b).fileName(), b, Kind::Folder);
    }
  }
  sidebar_->addSection(tr("System"));
  sidebar_->addPlace(tr("Root"), QStringLiteral("/"), Kind::Root);

  // The folder.
  pane_ = new FileSystemPane;
  pane_->setPickerMode(true);
  pane_->setActive(true);
  QString start = o.currentFolder;
  if (!QFileInfo(start).isDir()) {
    start = QSettings().value(QStringLiteral("picker/lastFolder")).toString();
  }
  if (!QFileInfo(start).isDir()) {
    start = QDir::homePath();
  }
  pane_->setPath(start);
  connect(sidebar_, &Sidebar::pathRequested, pane_, &FileSystemPane::setPath);

  // The footer: the status line and the filters.
  status_ = new QLabel;
  status_->setStyleSheet(QStringLiteral("color:%1;").arg(mango::theme::textDim.name()));
  auto *foot = new QHBoxLayout;
  foot->addWidget(status_, 1);
  if (!o.filters.isEmpty() && !o.directory) {
    filterBox_ = new QComboBox;
    for (const PickerFilter &f : o.filters) {
      filterBox_->addItem(f.name);
    }
    filterBox_->setCurrentIndex(o.currentFilter >= 0 && o.currentFilter < o.filters.size() ? o.currentFilter : 0);
    connect(filterBox_, &QComboBox::currentIndexChanged, this, &PickerDialog::applyFilter);
    foot->addWidget(filterBox_);
    applyFilter();
  }

  auto *body = new QHBoxLayout;
  body->addWidget(sidebar_);
  body->addWidget(pane_, 1);
  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(12, 12, 12, 12);
  root->setSpacing(8);
  root->addLayout(head);
  root->addLayout(body, 1);
  root->addLayout(foot);

  connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
  connect(accept_, &QPushButton::clicked, this, &PickerDialog::submit);
  connect(pane_, &FileSystemPane::summaryChanged, this, [this](const QString &t) {
    status_->setText(t);
    updateAccept();
  });
  // Enter or a double click on a file: that file is the answer.
  connect(pane_, &FileSystemPane::pickActivated, this, [this](const QString &p) {
    if (o_.directory || o_.kind == PickerOptions::Kind::SaveFiles) {
      return;
    }
    if (o_.kind == PickerOptions::Kind::Save) {
      name_->setText(QFileInfo(p).fileName());
      submit();
    } else {
      commit({p});
    }
  });
  updateAccept();
  if (name_ != nullptr) {
    name_->setFocus();
    const int dot = o.currentName.lastIndexOf(QLatin1Char('.'));
    name_->setSelection(0, dot > 0 ? dot : static_cast<int>(o.currentName.size())); // the name without the extension
  } else {
    pane_->focusView();
  }
}

int PickerDialog::filterIndex() const { return filterBox_ != nullptr ? filterBox_->currentIndex() : -1; }

void PickerDialog::applyFilter() {
  const int i = filterBox_ != nullptr ? filterBox_->currentIndex() : -1;
  pane_->setNameFilters(i >= 0 && i < o_.filters.size() ? globsOf(o_.filters[i]) : QStringList());
}

void PickerDialog::updateAccept() {
  bool ok = true;
  switch (o_.kind) {
  case PickerOptions::Kind::Open: ok = o_.directory || !pane_->pickedPaths().isEmpty(); break;
  case PickerOptions::Kind::Save: ok = !name_->text().trimmed().isEmpty(); break;
  case PickerOptions::Kind::SaveFiles: break;
  }
  accept_->setEnabled(ok);
}

// A folder inside an archive is not a place to save to; neither is a folder that cannot be written.
bool PickerDialog::ensureWritable(const QString &folder) {
  mango::archive::Split sp;
  if (mango::archive::splitVirtual(folder, &sp) || !QFileInfo(folder).isWritable()) {
    QMessageBox::warning(this, windowTitle(), tr("Cannot save to this folder: it is read-only."));
    return false;
  }
  return true;
}

void PickerDialog::commit(const QStringList &paths) {
  chosen_ = paths;
  if (!paths.isEmpty()) {
    const QFileInfo fi(paths.first());
    QSettings().setValue(QStringLiteral("picker/lastFolder"), fi.isDir() && o_.directory ? fi.absoluteFilePath() : fi.absolutePath());
  }
  accept();
}

void PickerDialog::submit() {
  const QString folder = pane_->path();
  switch (o_.kind) {
  case PickerOptions::Kind::Open: {
    QStringList picked = pane_->pickedPaths();
    if (o_.directory) {
      QStringList dirs;
      for (const QString &p : std::as_const(picked)) {
        if (QFileInfo(p).isDir()) {
          dirs << p;
        }
      }
      if (dirs.isEmpty()) {
        dirs << folder; // nothing selected: the folder that is open
      }
      commit(o_.multiple ? dirs : QStringList{dirs.first()});
      return;
    }
    QStringList files;
    for (const QString &p : std::as_const(picked)) {
      if (!QFileInfo(p).isDir()) {
        files << p;
      }
    }
    if (files.isEmpty()) {
      if (picked.size() == 1) {
        pane_->setPath(picked.first()); // a folder is selected: Open goes into it
      }
      return;
    }
    commit(o_.multiple ? files : QStringList{files.first()});
    return;
  }
  case PickerOptions::Kind::Save: {
    QString name = name_->text().trimmed();
    name = QFileInfo(name).fileName(); // no folders in the name
    if (name.isEmpty()) {
      return;
    }
    const QString target = QDir(folder).filePath(name);
    if (QFileInfo(target).isDir()) {
      pane_->setPath(target); // the name of a folder: go into it
      name_->setText(o_.currentName);
      return;
    }
    if (!ensureWritable(folder)) {
      return;
    }
    if (QFileInfo::exists(target) &&
        QMessageBox::question(this, windowTitle(), tr("\"%1\" already exists. Replace it?").arg(name),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
      return;
    }
    commit({target});
    return;
  }
  case PickerOptions::Kind::SaveFiles: {
    if (!ensureWritable(folder)) {
      return;
    }
    QStringList targets;
    bool anyExists = false;
    for (const QString &n : o_.fileNames) {
      const QString t = QDir(folder).filePath(QFileInfo(n).fileName());
      anyExists = anyExists || QFileInfo::exists(t);
      targets << t;
    }
    if (anyExists && QMessageBox::question(this, windowTitle(), tr("Some of these files already exist. Replace them?"),
                                           QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
      return;
    }
    commit(targets);
    return;
  }
  }
}