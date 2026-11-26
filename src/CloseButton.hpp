#pragma once
#include <QAbstractButton>
#include <QColor>
#include <QRectF>

class QPainter;

namespace mango::ui {
    // Draws the close mark into r: a cross, or a cross made of dots in themes with dotted widgets.
    // Override with [widget.close] style = cross | dots in a .ebtheme file.
    void paintCloseMark(QPainter *p, const QRectF &r, const QColor &color);
} // namespace mango::ui

// A close "×" button in the colors of the theme: the text color, the accent color on hover.
class CloseButton : public QAbstractButton {
public:
    explicit CloseButton(QWidget *parent = nullptr);
    QSize sizeHint() const override { return {24, 24}; }

protected:
    void paintEvent(QPaintEvent *) override;
    void enterEvent(QEnterEvent *) override;
    void leaveEvent(QEvent *) override;
};