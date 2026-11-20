#pragma once
#include <QColor>
#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <QVector>
#include <array>

struct SyntaxPalette {
  QColor keyword, type, string, number, comment, function, preproc, heading, variable;
  static SyntaxPalette dark();  // под Ebony
  static SyntaxPalette light(); // под Ivory
};

class SyntaxHighlighter : public QSyntaxHighlighter {
  Q_OBJECT
public:
  enum class Lang { None, Cpp, Python, Rust, Json, CMake, Markdown, Shell, Toml };

  explicit SyntaxHighlighter(QTextDocument *doc);

  static Lang detect(const QString &path);
  Lang language() const { return lang_; }

  // rehighlight=false: если сразу после вызова делается setPlainText(), документ
  // и так будет подсвечен, лишняя перекраска старого текста не нужна.
  void setLanguageForFile(const QString &path, bool rehighlight = true);
  void setPalette(const SyntaxPalette &p);

protected:
  void highlightBlock(const QString &text) override;

private:
  enum class Role { Keyword, Type, String, Number, Comment, Function, Preproc, Heading, Variable, Bold, Count };
  struct Rule {
    QRegularExpression re;
    Role role;
    int group;
  };
  struct Multi { // многострочная конструкция; номер в multis_ + 1 = состояние блока
    QRegularExpression start;
    QRegularExpression end;
    Role role;
  };
  void build(Lang l);
  void applyPalette();
  const QTextCharFormat &fmt(Role r) const { return fmts_[static_cast<size_t>(r)]; }

  Lang lang_ = Lang::None;
  SyntaxPalette palette_;
  QVector<Rule> rules_;
  QVector<Multi> multis_;
  std::array<QTextCharFormat, static_cast<size_t>(Role::Count)> fmts_;
};