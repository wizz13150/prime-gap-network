#pragma once
#include <QColor>
#include <QCursor>
#include <QLabel>
#include <QList>
#include <QPushButton>
#include <QResizeEvent>
#include <QSet>
#include <QToolTip>
#include <functional>

namespace pgn::ui {
// The legend of a table or of a chart, made of switches (Alex, 16 and 26 Dec 2026): a click hides or shows what the
// colour stands for, the outline takes that colour under the pointer, and the last one that is on stays on.
class LegendSwitches : public QWidget {
public:
    struct Entry {
        QString key, text;
        QColor color;
        bool counts = true; // false: may be switched off whatever the others are
        QString tip{};
    };
    std::function<void(const QString&)> onToggle;

    // oneLine: as wide as its switches. Otherwise as many lines as the width needs: a switch is never cut.
    LegendSwitches(const QString& prefix, const QString& lead, const QString& tip, const QList<Entry>& entries, bool oneLine, QWidget* parent = nullptr)
        : QWidget(parent), tip_(tip), oneLine_(oneLine)
    {
        // The bar that holds it shows through, whatever its style paints behind a plain widget.
        setProperty("legend", true);
        setStyleSheet("QWidget[legend=\"true\"]{background:transparent;}");
        if (!lead.isEmpty()) {
            lead_ = new QLabel(lead, this);
            lead_->setStyleSheet("color:#8fb3b6;font:12px 'Segoe UI';background:transparent;");
        }
        for (const auto& entry : entries) {
            auto* button = new QPushButton(this);
            button->setObjectName(prefix + entry.key);
            button->setCheckable(true);
            button->setChecked(true);
            button->setCursor(Qt::PointingHandCursor);
            button->setFocusPolicy(Qt::TabFocus);
            button->setFixedHeight(High);
            button->setAccessibleName(entry.text);
            const auto tint = [&](int alpha) { return QString("rgba(%1,%2,%3,%4)").arg(entry.color.red()).arg(entry.color.green()).arg(entry.color.blue()).arg(alpha); };
            button->setStyleSheet(QString("QPushButton{min-height:0;min-width:0;margin:0;border-radius:12px;padding:0 11px;font:12px 'Segoe UI';background:transparent;border:1px solid #1d4046;color:#6f9296;}"
                "QPushButton:checked{background:%1;border-color:%2;color:%4;} QPushButton:hover,QPushButton:focus{border-color:%3;}").arg(tint(34), tint(120), tint(220), entry.color.lighter(112).name()));
            connect(button, &QPushButton::clicked, this, [this, button, key = entry.key, counts = entry.counts] {
                if (counts && shown() == 0) {
                    button->setChecked(true);
                    QToolTip::showText(QCursor::pos(), LastOne, button);
                    return;
                }
                present(hidden());
                if (onToggle) onToggle(key);
            });
            switches_.append({entry, button});
        }
        present({});
    }
    QSet<QString> hidden() const
    {
        QSet<QString> out;
        for (const auto& s : switches_) if (!s.button->isChecked()) out.insert(s.entry.key);
        return out;
    }
    void present(const QSet<QString>& hidden)
    {
        for (const auto& s : switches_) {
            const bool on = !hidden.contains(s.entry.key);
            s.button->setChecked(on);
            s.button->setText((on ? QStringLiteral("●  ") : QStringLiteral("○  ")) + s.entry.text);
        }
        const bool last = shown() == 1;
        for (const auto& s : switches_)
            s.button->setToolTip((s.entry.tip.isEmpty() ? QString() : s.entry.tip + "\n") + (last && s.entry.counts && s.button->isChecked() ? LastOne : tip_));
        arrange();
    }

protected:
    void resizeEvent(QResizeEvent* event) override { QWidget::resizeEvent(event); if (!oneLine_) arrange(); }
    void showEvent(QShowEvent* event) override { QWidget::showEvent(event); arrange(); }

private:
    static constexpr int High = 24, Gap = 6;
    inline static const QString LastOne = QStringLiteral("At least one stays on");
    struct Switch { Entry entry; QPushButton* button; };
    int shown() const
    {
        int count = 0;
        for (const auto& s : switches_) count += s.entry.counts && s.button->isChecked();
        return count;
    }
    void arrange()
    {
        int x = 0, y = 0;
        if (lead_) {
            lead_->adjustSize();
            lead_->move(0, (High - lead_->height()) / 2);
            x = lead_->width() + Gap + 4;
        }
        for (const auto& s : switches_) {
            const int wide = s.button->sizeHint().width();
            if (!oneLine_ && x > 0 && x + wide > width()) { x = 0; y += High + Gap; }
            s.button->setGeometry(x, y, wide, High);
            x += wide + Gap;
        }
        if (oneLine_) setFixedSize(std::max(0, x - Gap), High);
        else if (minimumHeight() != y + High) setFixedHeight(y + High);
    }
    QString tip_;
    bool oneLine_{};
    QLabel* lead_{};
    QList<Switch> switches_;
};
}
