#pragma once
#include <QColor>
#include <QFontMetrics>
#include <QLabel>
#include <QResizeEvent>
#include <QStringList>
#include <QTextDocument>

namespace pgn::ui {
// One line of facts parted by " \u00b7 ", the block first and bold: "Block 874 \u00b7 23/12/2026 02:28 \u00b7 Computed 30.0 tickets/h". Where the place
// is short, whole facts leave and none is cut in the middle: first the hour, which the axis below shows too, then the last
// ones. The tooltip keeps the whole line.
class FactLine final : public QLabel {
public:
    explicit FactLine(QWidget* parent = nullptr) : QLabel(parent)
    {
        setTextFormat(Qt::RichText);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }
    // ink: the colour of the last fact, when it has one of its own. more: what only the tooltip tells.
    void setFacts(const QString& line, const QColor& ink = {}, const QString& more = {})
    {
        line_ = line;
        ink_ = ink;
        more_ = more;
        fit();
    }
    QStringList shownFacts() const { return shown_; }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QLabel::resizeEvent(event);
        fit();
    }

private:
    static QString mark() { return QStringLiteral(" \u00b7 "); }
    bool block() const { return line_.startsWith(QLatin1String("Block ")); }
    bool fits(const QStringList& facts) const
    {
        auto bold = font();
        bold.setBold(true);
        return QFontMetrics(block() ? bold : font()).horizontalAdvance(facts.first()) +
                   QFontMetrics(font()).horizontalAdvance(facts.size() > 1 ? mark() + facts.mid(1).join(mark()) : QString{}) + 2 <= contentsRect().width();
    }
    void fit()
    {
        ensurePolished();
        const auto all = line_.split(mark());
        auto facts = all;
        if (block() && facts.size() > 2 && !fits(facts)) facts.removeAt(1);
        bool last = true; // the last fact, and its colour, stay when only the hour leaves
        while (facts.size() > 1 && !fits(facts)) { facts.removeLast(); last = false; }
        const bool whole = facts.size() == all.size(), alone = facts.size() == 1;
        if (alone && !fits(facts)) facts[0] = fontMetrics().elidedText(facts[0], Qt::ElideRight, contentsRect().width());
        shown_ = facts;
        QString text = block() ? "<b>" + facts.first().toHtmlEscaped() + "</b>" : facts.first().toHtmlEscaped();
        for (qsizetype n = 1; n < facts.size(); ++n) {
            const auto fact = facts[n].toHtmlEscaped();
            const bool own = ink_.isValid() && last && n + 1 == facts.size();
            text += own ? "<span style='color:" + ink_.name() + "'>" + mark() + fact + "</span>" : mark() + fact;
        }
        if (text != this->text()) setText(text);
        QStringList tip;
        if (!whole || facts != all) tip << line_;
        if (!more_.isEmpty()) tip << more_;
        const auto words = tip.join('\n');
        setToolTip(Qt::mightBeRichText(words) ? Qt::convertFromPlainText(words) : words);
    }
    QString line_, more_;
    QColor ink_;
    QStringList shown_;
};
} // namespace pgn::ui
