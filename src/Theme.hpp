#pragma once
#include "SyntaxHighlighter.hpp"
#include <QChar>
#include <QColor>
#include <QFont>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPalette>
#include <QString>
#include <QStringList>

class QFileSystemWatcher;
class QTimer;

namespace mango::theme {
// Варианты оформления самописных виджетов. Значения берутся из секций [widget.*] темы
// (см. docs/THEMES.md) и пересчитываются при каждой смене темы.
enum class ProgressStyle { Smooth, Dots };       // полоса копирования: плавная или из точек
enum class IconStyle { Color, Mono };            // иконки файлов: цветные или одноцветные контурные
enum class RevealStyle { Circle, Dots, Wipe };   // анимация смены темы
enum class SelectionStyle { Bar, Fill, Dot };    // выделение строки: полоска слева, заливка акцентом, точка

// Текущие цвета. Не const: ThemeManager::apply() меняет их на лету, а виджеты читают их при отрисовке.
inline QColor bg{0x11, 0x13, 0x15};
inline QColor surface{0x1B, 0x1F, 0x21};
inline QColor elevated{0x29, 0x2F, 0x31};
inline QColor border{0x25, 0x2B, 0x2D};
inline QColor text{0xE8, 0xEC, 0xEB};
inline QColor textDim{0x92, 0x9C, 0x9A};
inline QColor accent{0xA3, 0xD9, 0x77};

inline ProgressStyle progressStyle = ProgressStyle::Smooth;
inline IconStyle iconStyle = IconStyle::Color;
inline RevealStyle revealStyle = RevealStyle::Circle;
inline SelectionStyle selectionStyle = SelectionStyle::Bar;
inline QStringList displayFonts; // шрифт крупных надписей (проценты, заголовки); пусто = обычный

// Параметры виджетов текущей темы из секций [widget.*]: ключ "progress.shape", "row.selection" и т.д.
// (в нижнем регистре). Читайте через prop()/propInt()/propBool()/propColor(), а не напрямую.
inline QHash<QString, QString> widgetProps;
// Дополнительный Qt-стиль из секции [qss] текущей темы (переменные уже подставлены).
inline QString themeQss;

namespace metrics {
inline int radius = 8;
inline int radiusSmall = 6;
inline int rowHeight = 30;
inline int fontSize = 13; // px
inline constexpr int pad = 8;
inline constexpr int bpHidePreview = 900;
inline constexpr int bpCollapseSidebar = 650;
inline constexpr int bpCompactColumns = 500;
} // namespace metrics

// Описание темы (встроенной или из файла .ebtheme).
struct Theme {
  QString name;
  QString author;
  QString file; // пусто = встроенная
  bool dark = true;
  QColor bg, surface, elevated, border, text, textDim, accent;
  int radius = 8;
  int radiusSmall = 6;
  int rowHeight = 30;
  int fontSize = 13;
  QStringList fontUi;                 // семейства интерфейса по порядку предпочтения; пусто = системный шрифт
  QStringList fontDisplay;            // шрифт крупных надписей; пусто = как интерфейс
  QHash<QString, QString> props;      // параметры [widget.*]: "progress.shape" -> "dots"
  QString qss;                        // «сырой» текст секции [qss] (с переменными @...)
  SyntaxPalette syntax = SyntaxPalette::dark();

  static Theme ebony();
  static Theme ivory();
  static Theme nothing();
};

// Загружает темы, применяет выбранную без перезапуска и следит за папкой тем.
class ThemeManager : public QObject {
  Q_OBJECT
public:
  static ThemeManager &instance();

  void init(); // после создания QApplication: загрузить темы и применить сохранённую
  const Theme &current() const { return current_; }
  const QList<Theme> &themes() const { return themes_; }
  QStringList names() const;
  QString themesDir() const; // ~/.config/ebony/themes
  bool apply(const QString &name);
  void reload();        // перечитать папку тем
  void refreshSyntax(); // выдать подсветке палитру текущей темы (после создания превью)

signals:
  void changed(const QString &name); // тема применена
  void listChanged();                // набор тем изменился

private:
  ThemeManager();
  void applyTheme(const Theme &t, bool persist);
  void recolorWidgets(const Theme &from, const Theme &to);
  void ensureExample() const;
  int indexOf(const QString &name) const;

  QList<Theme> themes_;
  Theme current_;
  QFont defaultFont_;
  QFileSystemWatcher *watcher_ = nullptr;
  QTimer *reloadTimer_ = nullptr;
  bool initialized_ = false;
};

QString styleSheet(); // единый QSS приложения (встроенный + [qss] темы)
QPalette buildPalette();
QColor gitColor(QChar status);
// Шрифт крупных надписей: base с семействами из темы (если заданы).
QFont displayFont(const QFont &base);

// Параметры виджетов из темы. key — "виджет.параметр", регистр не важен: prop("progress.dotSize", ...).
QString prop(const QString &key, const QString &def = QString());
int propInt(const QString &key, int def);
bool propBool(const QString &key, bool def);
// Цвет: "#RRGGBB", имя цвета Qt или токен темы (bg, surface, elevated, border, text, textDim, accent).
QColor propColor(const QString &key, const QColor &def);
} // namespace mango::theme

namespace mango::format {
// Десятичные единицы (SI): 1 kB = 1000 B.
inline QString size(qint64 bytes) {
  if (bytes < 1000) {
    return QStringLiteral("%1 B").arg(bytes);
  }
  const QStringList units{QStringLiteral("kB"), QStringLiteral("MB"), QStringLiteral("GB"), QStringLiteral("TB")};
  double v = static_cast<double>(bytes);
  int u = -1;
  do {
    v /= 1000.0;
    ++u;
  } while (v >= 1000.0 && u < static_cast<int>(units.size()) - 1);
  return QStringLiteral("%1 %2").arg(v, 0, 'f', 1).arg(units[u]);
}
} // namespace mango::format