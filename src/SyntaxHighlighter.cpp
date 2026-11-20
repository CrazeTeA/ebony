#include "SyntaxHighlighter.hpp"
#include <QFileInfo>
#include <QHash>
#include <algorithm>

namespace {
using PO = QRegularExpression::PatternOption;

QRegularExpression re(const QString &p, QRegularExpression::PatternOptions o = PO::NoPatternOption) {
  return QRegularExpression(p, o);
}

// "a b c" -> \b(?:a|b|c)\b
QRegularExpression words(const QString &list, bool caseInsensitive = false) {
  const QStringList w = list.split(QLatin1Char(' '), Qt::SkipEmptyParts);
  return re(QStringLiteral("\\b(?:") + w.join(QLatin1Char('|')) + QStringLiteral(")\\b"),
            caseInsensitive ? PO::CaseInsensitiveOption : PO::NoPatternOption);
}

constexpr int kMaxLine = 5000;
} // namespace

SyntaxPalette SyntaxPalette::dark() {
  return {QColor(QStringLiteral("#A3D977")), QColor(QStringLiteral("#7FC8D9")), QColor(QStringLiteral("#E5C07B")),
          QColor(QStringLiteral("#E59F67")), QColor(QStringLiteral("#6B7573")), QColor(QStringLiteral("#8FB8F0")),
          QColor(QStringLiteral("#D98FB0")), QColor(QStringLiteral("#A3D977")), QColor(QStringLiteral("#C3A6F0"))};
}

SyntaxPalette SyntaxPalette::light() {
  return {QColor(QStringLiteral("#5B8A1E")), QColor(QStringLiteral("#1F7A8C")), QColor(QStringLiteral("#A66A00")),
          QColor(QStringLiteral("#B5541E")), QColor(QStringLiteral("#9AA09E")), QColor(QStringLiteral("#2F5FA8")),
          QColor(QStringLiteral("#A63D6F")), QColor(QStringLiteral("#5B8A1E")), QColor(QStringLiteral("#7A4FC2"))};
}

SyntaxHighlighter::SyntaxHighlighter(QTextDocument *doc) : QSyntaxHighlighter(doc), palette_(SyntaxPalette::dark()) {
  applyPalette();
}

void SyntaxHighlighter::setPalette(const SyntaxPalette &p) {
  palette_ = p;
  applyPalette();
  rehighlight();
}

void SyntaxHighlighter::applyPalette() {
  const auto mk = [](const QColor &c, bool bold = false, bool italic = false) {
    QTextCharFormat f;
    f.setForeground(c);
    if (bold) {
      f.setFontWeight(QFont::DemiBold);
    }
    f.setFontItalic(italic);
    return f;
  };
  const auto set = [this](Role r, const QTextCharFormat &f) { fmts_[static_cast<size_t>(r)] = f; };
  set(Role::Keyword, mk(palette_.keyword));
  set(Role::Type, mk(palette_.type));
  set(Role::String, mk(palette_.string));
  set(Role::Number, mk(palette_.number));
  set(Role::Comment, mk(palette_.comment, false, true));
  set(Role::Function, mk(palette_.function));
  set(Role::Preproc, mk(palette_.preproc));
  set(Role::Heading, mk(palette_.heading, true));
  set(Role::Variable, mk(palette_.variable));
  set(Role::Bold, mk(palette_.type, true));
}

SyntaxHighlighter::Lang SyntaxHighlighter::detect(const QString &path) {
  const QFileInfo fi(path);
  const QString name = fi.fileName().toLower();
  if (name == QLatin1String("cmakelists.txt")) {
    return Lang::CMake;
  }
  static const QHash<QString, Lang> byName = {
      {QStringLiteral("pkgbuild"), Lang::Shell}, {QStringLiteral(".bashrc"), Lang::Shell},
      {QStringLiteral(".zshrc"), Lang::Shell},   {QStringLiteral(".profile"), Lang::Shell},
      {QStringLiteral(".zprofile"), Lang::Shell}};
  if (byName.contains(name)) {
    return byName.value(name);
  }
  static const QHash<QString, Lang> byExt = {
      {QStringLiteral("c"), Lang::Cpp},      {QStringLiteral("h"), Lang::Cpp},
      {QStringLiteral("cc"), Lang::Cpp},     {QStringLiteral("cxx"), Lang::Cpp},
      {QStringLiteral("cpp"), Lang::Cpp},    {QStringLiteral("hpp"), Lang::Cpp},
      {QStringLiteral("hh"), Lang::Cpp},     {QStringLiteral("hxx"), Lang::Cpp},
      {QStringLiteral("py"), Lang::Python},  {QStringLiteral("pyw"), Lang::Python},
      {QStringLiteral("rs"), Lang::Rust},    {QStringLiteral("json"), Lang::Json},
      {QStringLiteral("cmake"), Lang::CMake}, {QStringLiteral("md"), Lang::Markdown},
      {QStringLiteral("markdown"), Lang::Markdown}, {QStringLiteral("sh"), Lang::Shell},
      {QStringLiteral("bash"), Lang::Shell}, {QStringLiteral("zsh"), Lang::Shell},
      {QStringLiteral("toml"), Lang::Toml},  {QStringLiteral("ini"), Lang::Toml},
      {QStringLiteral("conf"), Lang::Toml},  {QStringLiteral("cfg"), Lang::Toml},
      {QStringLiteral("desktop"), Lang::Toml}};
  return byExt.value(fi.suffix().toLower(), Lang::None);
}

void SyntaxHighlighter::setLanguageForFile(const QString &path, bool doRehighlight) {
  const Lang l = detect(path);
  if (l == lang_) {
    return;
  }
  lang_ = l;
  build(l);
  if (doRehighlight) {
    rehighlight();
  }
}

void SyntaxHighlighter::build(Lang l) {
  rules_.clear();
  multis_.clear();
  const auto add = [this](const QRegularExpression &r, Role role, int group = 0) {
    rules_.push_back({r, role, group});
  };
  const QRegularExpression dq = re(QStringLiteral("\"(?:[^\"\\\\]|\\\\.)*\""));
  const QRegularExpression sq = re(QStringLiteral("'(?:[^'\\\\]|\\\\.)*'"));
  const QRegularExpression call = re(QStringLiteral("\\b[A-Za-z_]\\w*(?=\\s*\\()"));
  const QRegularExpression camel = re(QStringLiteral("\\b[A-Z][A-Za-z0-9_]*\\b"));
  const QRegularExpression num = re(QStringLiteral(
      "\\b(?:0[xX][0-9a-fA-F_']+|\\d[\\d_']*(?:\\.\\d+)?(?:[eE][+-]?\\d+)?[uUlLfFiu0-9]*)\\b"));

  switch (l) {
  case Lang::Cpp:
    add(call, Role::Function);
    add(camel, Role::Type);
    add(words(QStringLiteral("u?int(?:8|16|32|64)?_t size_t ptrdiff_t")), Role::Type);
    add(words(QStringLiteral(
             "alignas alignof auto bool break case catch char class concept const consteval constexpr "
             "constinit const_cast continue co_await co_return co_yield decltype default delete do double "
             "dynamic_cast else enum explicit export extern false final float for friend goto if inline int "
             "long mutable namespace new noexcept nullptr operator override private protected public "
             "reinterpret_cast requires return short signed sizeof static static_assert static_cast struct "
             "switch template this thread_local throw true try typedef typeid typename union unsigned using "
             "virtual void volatile while")),
        Role::Keyword);
    add(num, Role::Number);
    add(re(QStringLiteral("^\\s*#\\s*\\w+")), Role::Preproc);
    add(re(QStringLiteral("^\\s*#\\s*include\\s*(<[^>]+>)")), Role::String, 1);
    add(dq, Role::String);
    add(sq, Role::String);
    add(re(QStringLiteral("//[^\\n]*")), Role::Comment);
    multis_.push_back({re(QStringLiteral("/\\*")), re(QStringLiteral("\\*/")), Role::Comment});
    break;

  case Lang::Python:
    add(call, Role::Function);
    add(camel, Role::Type);
    add(words(QStringLiteral(
             "and as assert async await break class continue def del elif else except finally for from global "
             "if import in is lambda nonlocal not or pass raise return try while with yield match case "
             "True False None")),
        Role::Keyword);
    add(words(QStringLiteral("self cls print len range int str float list dict set tuple bool open super "
                             "isinstance enumerate zip map filter")),
        Role::Variable);
    add(num, Role::Number);
    add(re(QStringLiteral("^\\s*@[\\w.]+")), Role::Preproc);
    add(re(QStringLiteral("(?:\\b[rRbBfFuU]{1,2})?\"(?:[^\"\\\\]|\\\\.)*\"")), Role::String);
    add(re(QStringLiteral("(?:\\b[rRbBfFuU]{1,2})?'(?:[^'\\\\]|\\\\.)*'")), Role::String);
    add(re(QStringLiteral("#[^\\n]*")), Role::Comment);
    multis_.push_back({re(QStringLiteral("\"\"\"")), re(QStringLiteral("\"\"\"")), Role::String});
    multis_.push_back({re(QStringLiteral("'''")), re(QStringLiteral("'''")), Role::String});
    break;

  case Lang::Rust:
    add(call, Role::Function);
    add(camel, Role::Type);
    add(words(QStringLiteral("i8 i16 i32 i64 i128 isize u8 u16 u32 u64 u128 usize f32 f64 bool char str")),
        Role::Type);
    add(words(QStringLiteral(
             "as async await break const continue crate dyn else enum extern false fn for if impl in let loop "
             "match mod move mut pub ref return self Self static struct super trait true type unsafe use "
             "where while")),
        Role::Keyword);
    add(re(QStringLiteral("\\b\\w+!")), Role::Preproc);
    add(num, Role::Number);
    add(re(QStringLiteral("'[a-z_]+\\b(?!')")), Role::Variable); // времена жизни
    add(re(QStringLiteral("#!?\\[[^\\]]*\\]")), Role::Preproc);
    add(dq, Role::String);
    add(re(QStringLiteral("'(?:[^'\\\\]|\\\\.)'")), Role::String);
    add(re(QStringLiteral("//[^\\n]*")), Role::Comment);
    multis_.push_back({re(QStringLiteral("/\\*")), re(QStringLiteral("\\*/")), Role::Comment});
    break;

  case Lang::Json:
    add(num, Role::Number);
    add(words(QStringLiteral("true false null")), Role::Keyword);
    add(dq, Role::String);
    add(re(QStringLiteral("\"(?:[^\"\\\\]|\\\\.)*\"(?=\\s*:)")), Role::Type); // ключи
    break;

  case Lang::CMake:
    add(call, Role::Function);
    add(words(QStringLiteral("if else elseif endif foreach endforeach while endwhile function endfunction macro "
                             "endmacro return break continue"),
              true),
        Role::Keyword);
    add(words(QStringLiteral("PRIVATE PUBLIC INTERFACE REQUIRED COMPONENTS OPTIONAL_COMPONENTS STATIC SHARED "
                             "ON OFF TRUE FALSE")),
        Role::Type);
    add(re(QStringLiteral("\\$\\{[^}]*\\}|\\$ENV\\{[^}]*\\}")), Role::Variable);
    add(num, Role::Number);
    add(dq, Role::String);
    add(re(QStringLiteral("#[^\\n]*")), Role::Comment);
    multis_.push_back({re(QStringLiteral("#\\[\\[")), re(QStringLiteral("\\]\\]")), Role::Comment});
    break;

  case Lang::Shell:
    add(words(QStringLiteral("if then else elif fi for while do done case esac in function select until return "
                             "exit local export readonly source")),
        Role::Keyword);
    add(re(QStringLiteral("\\$\\{[^}]*\\}|\\$[A-Za-z_]\\w*|\\$[0-9@#?!*$]")), Role::Variable);
    add(num, Role::Number);
    add(dq, Role::String);
    add(re(QStringLiteral("'[^']*'")), Role::String);
    add(re(QStringLiteral("(?<![\\\\$])#[^\\n]*")), Role::Comment);
    add(re(QStringLiteral("^#![^\\n]*")), Role::Preproc);
    break;

  case Lang::Markdown:
    add(re(QStringLiteral("^\\s*(?:[-*+]|\\d+\\.)\\s")), Role::Keyword);
    add(re(QStringLiteral("^>[^\\n]*")), Role::Comment);
    add(re(QStringLiteral("\\*\\*[^*]+\\*\\*|__[^_]+__")), Role::Bold);
    add(re(QStringLiteral("`[^`]+`")), Role::String);
    add(re(QStringLiteral("\\[[^\\]]+\\]\\([^)]+\\)")), Role::Function);
    add(re(QStringLiteral("^#{1,6}\\s[^\\n]*")), Role::Heading);
    multis_.push_back({re(QStringLiteral("^```")), re(QStringLiteral("^```")), Role::String});
    break;

  case Lang::Toml:
    add(re(QStringLiteral("^\\s*[A-Za-z0-9_.\\-]+(?=\\s*=)")), Role::Function);
    add(words(QStringLiteral("true false")), Role::Keyword);
    add(num, Role::Number);
    add(dq, Role::String);
    add(sq, Role::String);
    add(re(QStringLiteral("^\\s*\\[[^\\]]+\\]")), Role::Heading);
    add(re(QStringLiteral("(?:^|\\s)#[^\\n]*|^\\s*;[^\\n]*")), Role::Comment);
    multis_.push_back({re(QStringLiteral("\"\"\"")), re(QStringLiteral("\"\"\"")), Role::String});
    break;

  case Lang::None:
    break;
  }
}

void SyntaxHighlighter::highlightBlock(const QString &text) {
  const int prev = std::max(previousBlockState(), 0);
  setCurrentBlockState(prev);
  if (lang_ == Lang::None || text.size() > kMaxLine) {
    return; // длинные строки (минифицированный JSON) не красим: регулярки на них дороги
  }
  setCurrentBlockState(0);

  for (const Rule &r : std::as_const(rules_)) {
    auto it = r.re.globalMatch(text);
    while (it.hasNext()) {
      const auto m = it.next();
      const int s = m.capturedStart(r.group);
      if (s >= 0) {
        setFormat(s, m.capturedLength(r.group), fmt(r.role));
      }
    }
  }

  // Многострочные конструкции перекрывают однострочные правила.
  int pos = 0;
  int state = prev;
  while (!multis_.isEmpty()) {
    int from = pos;
    int searchFrom = pos;
    if (state == 0) {
      int best = -1;
      int bestEnd = 0;
      int which = -1;
      for (int i = 0; i < multis_.size(); ++i) {
        const auto m = multis_[i].start.match(text, pos);
        if (m.hasMatch() && (best < 0 || m.capturedStart() < best)) {
          best = m.capturedStart();
          bestEnd = m.capturedEnd();
          which = i;
        }
      }
      if (which < 0) {
        break;
      }
      state = which + 1;
      from = best;
      searchFrom = bestEnd;
    }
    const Multi &mu = multis_[state - 1];
    const auto e = mu.end.match(text, searchFrom);
    if (!e.hasMatch()) {
      setFormat(from, static_cast<int>(text.size()) - from, fmt(mu.role));
      setCurrentBlockState(state); // блок продолжается на следующей строке
      return;
    }
    setFormat(from, e.capturedEnd() - from, fmt(mu.role));
    pos = e.capturedEnd();
    state = 0;
  }
}