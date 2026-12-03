#pragma once
#include <QDialog>
#include <QList>
#include <QString>
#include <QStringList>

class FileSystemPane;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class Sidebar;

// One rule of a file filter of the portal: type 0 = glob pattern ("*.png"), 1 = MIME type ("image/png", "image/*").
struct PickerRule {
    uint type = 0;
    QString pattern;
};
struct PickerFilter {
    QString name;
    QList<PickerRule> rules;
};

// What an application asked for (the options of the FileChooser portal).
struct PickerOptions {
    enum class Kind { Open, Save, SaveFiles };
    Kind kind = Kind::Open;
    QString title;
    QString acceptLabel;
    bool multiple = false;
    bool directory = false; // choose folders
    QList<PickerFilter> filters;
    int currentFilter = -1;
    QString currentName;   // Save: the suggested file name
    QString currentFolder; // the folder to start in
    QStringList fileNames; // SaveFiles: the names of the files to save
};

// A file chooser made of the Ebony panel: places on the left, the folder on the right. The result is chosen().
class PickerDialog : public QDialog {
    Q_OBJECT
  public:
    explicit PickerDialog(const PickerOptions &o, QWidget *parent = nullptr);
    QStringList chosen() const { return chosen_; } // absolute paths (SaveFiles: one per name, in the same order)
    int filterIndex() const;                       // the filter that was selected, -1 if there are none

private:
    void submit();
    void commit(const QStringList &paths);
    void applyFilter();
    void updateAccept();
    bool ensureWritable(const QString &folder);

    PickerOptions o_;
    QStringList chosen_;
    FileSystemPane *pane_ = nullptr;
    Sidebar *sidebar_ = nullptr;
    QPushButton *accept_ = nullptr;
    QLineEdit *name_ = nullptr;
    QComboBox *filterBox_ = nullptr;
    QLabel *status_ = nullptr;
};