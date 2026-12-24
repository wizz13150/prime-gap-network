#pragma once
// The words of the Explorer, explained once: the same sentence shows under the pointer and in the Words panel.
#include <QKeyEvent>
#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QRegularExpression>
#include <QHash>
#include <QString>
#include <QVBoxLayout>
#include <QVector>
#include <functional>

namespace pgn::ui {
// Does this name read "You", whole or as one of its words ("You (real)")? Compared as the eye does: without accents, with
// the letters of other alphabets that are drawn like these three. Upsilon is drawn Y as a capital and u as a small letter.
inline bool explorerReadsYou(const QString& name){
    static const QHash<uint,char> drawn{{U'\u03a5','y'},{U'\u03b3','y'},{U'\u0423','y'},{U'\u0443','y'},{U'\u04ae','y'},{U'\u04af','y'},{U'\u028f','y'},{U'\u039f','o'},{U'\u03bf','o'},{U'\u041e','o'},{U'\u043e','o'},
        {U'\u0555','o'},{U'\u0585','o'},{U'\u1d0f','o'},{U'0','o'},{U'\u03c5','u'},{U'\u057d','u'},{U'\u054d','u'},{U'\u028b','u'},{U'\u1d1c','u'}};
    QString whole,word;bool found=false;const auto end=[&]{found|=word==QStringLiteral("you");word.clear();};
    for(const auto code:name.normalized(QString::NormalizationForm_KD).toUcs4()){const char32_t c=code;if(QChar::isMark(c))continue;if(!QChar::isLetterOrNumber(c)){end();continue;}
        const auto it=drawn.constFind(c);const auto one=it!=drawn.cend()?QString(QLatin1Char(*it)):QString::fromUcs4(&c,1).toLower();whole+=one;word+=one;}
    end();return found||whole==QStringLiteral("you");
}
// Who found a gap, as the lists of prime gaps write it: the public name of the miner, then the network that searched.
inline QString explorerCredit(const QString& name){return name.isEmpty()?QStringLiteral("PGN"):name+QStringLiteral(", PGN");}
// A name that somebody chose, made safe to show anywhere: no markup, nothing invisible, none of the marks this page draws
// itself (★, ·), 32 characters at most. A name that reads "You" or looks like an address is not used: the address shows.
// Public names only: the user's own word for a contact is shown as they typed it.
inline QString explorerName(const QString& typed){
    static const QString marks=QString::fromUtf8("<>&★☆⭐✭✮✯✪⋆·•∙⋅‧・✕⠀");QString out;int count=0,over=0;bool space=false;
    for(const auto code:typed.left(400).normalized(QString::NormalizationForm_KC).toUcs4()){const char32_t c=code;
        if(QChar::isSpace(c)){space=!out.isEmpty();continue;}const auto one=QString::fromUcs4(&c,1);
        switch(QChar::category(c)){case QChar::Other_Control:case QChar::Other_Format:case QChar::Other_Surrogate:case QChar::Other_PrivateUse:case QChar::Other_NotAssigned:continue;default:break;}
        if(marks.contains(one)||c==0x115f||c==0x1160)continue;
        over=QChar::isMark(c)?over+1:0;if(over>2||(over&&out.isEmpty()))continue;   // a pile of accents would cover the lines around it
        if(count+(space?1:0)>=32)break;if(space){out+=QLatin1Char(' ');++count;space=false;}out+=one;++count;}
    static const QRegularExpression address(QString::fromUtf8("^t?pgn\\S*(…|\\.\\.)|^t?pgn[a-z0-9]{20,}$"),QRegularExpression::CaseInsensitiveOption);
    return explorerReadsYou(out)||address.match(out).hasMatch()?QString():out;
}
struct ExplorerWord { const char *word,*text; };
inline const QVector<ExplorerWord>& explorerWords(){
    static const QVector<ExplorerWord> words{
        {"Gap","The distance between a prime number and the next one. PGN looks for unusually long ones."},
        {"Merit","How rare a gap is: its length divided by the natural logarithm of its first prime. An average gap has a merit of 1."},
        {"Difficulty","The merit a gap must reach to be a Gold. The chain sets it, block after block."},
        {"Gold","A gap whose merit reaches the difficulty. It makes a block and pays the miner who found it at once."},
        {"Rosette","A gap that comes close to a Gold: Silver within 1 of the difficulty, Bronze within 2, Rust within 3. A block inscribes the rosettes, the next Gold pays them."},
        {"Range","The stretch of numbers a miner computes. Two ranges never share a number."},
        {"Ticket","A range and its two audits, taken as one: a miner computes the range and hands back a report, two audits check it, then a block settles the ticket."},
        {"Audit","Another computation of parts of a range, chosen after its report was handed back. Two audits must agree with the report."},
        {"Settled","The report and both audits of a ticket are written in a block. Its rosettes can then be paid."},
        {"Rosette pot","Coins set aside by the Gold blocks for the rosettes. All the rosettes of a colour in one block share the pot of that colour equally."},
        {"Audit pot","Coins set aside for the audits, paid every week."},
        {"Network power","Numbers searched per second by all the graphics cards at work: the ranges each miner started in an hour, divided by that time. For blocks older than the tickets read by this computer: the ranges settled in the three hours before, divided by those three hours."},
        {"Best for this length","The highest merit anyone has found for a gap of exactly this length, from the public Prime Gap List. It is not the world record of all gaps."},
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
        auto* text=new QLabel(html);text->setTextFormat(Qt::RichText);text->setObjectName("pgn-explorer-words-text");text->setWordWrap(true);text->setAlignment(Qt::AlignTop);text->setTextInteractionFlags(Qt::TextSelectableByMouse);text->setStyleSheet("font:13px 'Segoe UI';color:#e8fffb;padding-right:8px;");scroll->setWidget(text);box->addWidget(scroll,1);connect(close_,&QPushButton::clicked,this,[this]{shut();});hide();
    }
    void open(const QRect& where){setGeometry(where);show();raise();close_->setFocus(Qt::OtherFocusReason);}
    void shut(){hide();if(onClose)onClose();}
protected:
    void keyPressEvent(QKeyEvent* e)override{if(e->key()==Qt::Key_Escape)shut();else QFrame::keyPressEvent(e);}
private:
    QPushButton* close_{};
};
} // namespace pgn::ui
