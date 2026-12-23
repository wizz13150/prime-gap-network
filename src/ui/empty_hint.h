#pragma once
#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QEvent>
#include <QLabel>
#include <algorithm>
#include <functional>

namespace pgn::ui {
// An empty list is never a dark hole: in its middle, one or two plain sentences say what will come there and what to do.
// The view keeps its clicks and its keys; the sentences leave with the first row.
class EmptyHint final : public QLabel {
public:
    // empty: for a list that keeps blank rows. Without it, a list is empty when it has no row.
    EmptyHint(QAbstractItemView* view, const QString& text, std::function<bool()> empty = {})
        : QLabel(text, view->viewport()), view_(view), empty_(std::move(empty))
    {
        setObjectName("pgn-empty-hint");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAlignment(Qt::AlignCenter);
        setWordWrap(true);
        setTextFormat(Qt::PlainText);
        setStyleSheet("QLabel#pgn-empty-hint{background:transparent;border:0;color:#8fb9bd;font:13px 'Segoe UI';padding:12px;}");
        // Over blank rows the sentences need their own ground.
        if (empty_) setStyleSheet(styleSheet() + "QLabel#pgn-empty-hint{background:#04161c;}");
        view->viewport()->installEventFilter(this);
        const auto* model = view->model();
        connect(model, &QAbstractItemModel::rowsInserted, this, [this] { refresh(); });
        connect(model, &QAbstractItemModel::rowsRemoved, this, [this] { refresh(); });
        connect(model, &QAbstractItemModel::modelReset, this, [this] { refresh(); });
        refresh();
    }
    void refresh()
    {
        const bool empty = empty_ ? empty_() : !view_->model()->rowCount();
        shown_ = empty;
        if (empty) place();
        else hide();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::Resize) place();
        return QLabel::eventFilter(watched, event);
    }

private:
    void place()
    {
        const auto box = view_->viewport()->rect();
        const int width = empty_ ? box.width() : std::min(box.width(), 520);
        setGeometry(box.x() + (box.width() - width) / 2, box.y(), width, box.height());
        // Too small a list keeps its silence rather than half a sentence.
        setVisible(shown_ && heightForWidth(width) <= box.height());
    }
    QAbstractItemView* view_;
    std::function<bool()> empty_;
    bool shown_{};
};
} // namespace pgn::ui
