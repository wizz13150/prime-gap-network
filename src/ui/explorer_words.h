#pragma once
// The words of the Explorer, explained once: the same sentence shows under the pointer and in the Words panel.
#include <QKeyEvent>
#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QString>
#include <QVBoxLayout>
#include <QVector>
#include <functional>

namespace pgn::ui {
struct ExplorerWord { const char *word,*text; };
inline const QVector<ExplorerWord>& explorerWords(){
    static const QVector<ExplorerWord> words{
        {"Gap","The distance between a prime number and the next one. PGN looks for unusually long ones."},
        {"Merit","How rare a gap is: its length divided by the natural logarithm of its first prime. An average gap has a merit of 1."},
        {"Difficulty","The merit a gap must reach to be a Gold. The chain sets it, block after block."},
        {"Gold","A gap whose merit reaches the difficulty. It makes a block and pays the miner who found it at once."},
        {"Rosette","A gap that comes close to a Gold: Silver within 1 of the difficulty, Bronze within 2, Rust within 3. A block inscribes the rosettes, the next Gold pays them."},
        {"Range","The stretch of numbers a miner searches for one ticket. Two tickets never share a number."},
        {"Ticket","The right to search one range. The miner hands back a report, two audits check it, then a block settles it."},
        {"Audit","Another computation of parts of a range, chosen after its report was handed back. Two audits must agree with the report."},
        {"Settled","The report and both audits of a ticket are written in a block. Its rosettes can then be paid."},
        {"Rosette pot","Coins set aside by the Gold blocks for the rosettes. All the rosettes of a colour in one block share the pot of that colour equally."},
        {"Audit pot","Coins set aside for the audits, paid every week."},
        {"Network power","Numbers searched per second by everybody, approximate (≈): the ranges settled in the last three hours, divided by those three hours. A range settled late counts late."},
        {"World record","The best merit known for a gap of exactly this length, from the public list Horizon keeps."},
        {"Block hash","The fingerprint of a block. Two blocks never have the same one: it is what to compare or to share."}};
    return words;
}
inline QString explorerWord(const QString& word){for(const auto& w:explorerWords())if(word.compare(QString::fromUtf8(w.word),Qt::CaseInsensitive)==0)return QString::fromUtf8(w.text);return {};}

// The Words panel, on the right of the page. Escape, F1 or its button closes it and gives the focus back.
class ExplorerWordsPanel final:public QFrame {
public:
    std::function<void()> onClose;
    explicit ExplorerWordsPanel(QWidget* parent):QFrame(parent){
        setObjectName("pgn-explorer-words");setStyleSheet("QFrame#pgn-explorer-words{background:#061b22;border:1px solid #2a737e;border-radius:8px;}QFrame#pgn-explorer-words QScrollArea,QFrame#pgn-explorer-words QScrollArea>QWidget>QWidget{background:transparent;border:0;}");
        auto* box=new QVBoxLayout(this);box->setContentsMargins(16,12,10,12);box->setSpacing(8);auto* line=new QHBoxLayout;auto* title=new QLabel("What the words mean");title->setStyleSheet("font:600 16px 'Segoe UI';color:#e8fffb;");close_=new QPushButton("Close");close_->setObjectName("pgn-explorer-words-close");line->addWidget(title,1);line->addWidget(close_);box->addLayout(line);
        auto* scroll=new QScrollArea;scroll->setWidgetResizable(true);scroll->setFrameShape(QFrame::NoFrame);scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);scroll->setFocusPolicy(Qt::TabFocus);QString html;for(const auto& w:explorerWords())html+=QString("<p style='margin:0 0 12px 0'><b style='color:#69efc5'>%1</b><br>%2</p>").arg(QString::fromUtf8(w.word),QString::fromUtf8(w.text).toHtmlEscaped());
        auto* text=new QLabel(html);text->setObjectName("pgn-explorer-words-text");text->setWordWrap(true);text->setAlignment(Qt::AlignTop);text->setTextInteractionFlags(Qt::TextSelectableByMouse);text->setStyleSheet("font:13px 'Segoe UI';color:#e8fffb;padding-right:8px;");scroll->setWidget(text);box->addWidget(scroll,1);connect(close_,&QPushButton::clicked,this,[this]{shut();});hide();
    }
    void open(const QRect& where){setGeometry(where);show();raise();close_->setFocus(Qt::OtherFocusReason);}
    void shut(){hide();if(onClose)onClose();}
protected:
    void keyPressEvent(QKeyEvent* e)override{if(e->key()==Qt::Key_Escape)shut();else QFrame::keyPressEvent(e);}
private:
    QPushButton* close_{};
};
} // namespace pgn::ui
