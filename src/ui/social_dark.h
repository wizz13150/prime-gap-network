#pragma once
#include "social/social_bbcode.h"
#include <QColor>
#include <QCryptographicHash>
#include <QString>
#include <utility>
namespace pgn::ui {
// One palette for the whole Social tab. Values are Horizon's own
// (render/horizon_workspace_style.h, merit_palette.h): the tab is a room of
// the same house, not a light island.
namespace SocialDark {
constexpr QRgb Deep=0xff020f15;         // rails, wells
constexpr QRgb Base=0xff03131a;         // conversation background
constexpr QRgb Surface=0xff082c34;      // cards, composer
constexpr QRgb Hover=0xff06202a;        // message under the pointer
constexpr QRgb Raised=0xff0b333d;       // hovered control
constexpr QRgb Selected=0xff10444f;     // selected row, pressed
constexpr QRgb Border=0xff173a43;
constexpr QRgb BorderStrong=0xff245e69;
constexpr QRgb Accent=0xff69efc5;
constexpr QRgb AccentDim=0xff4bc9b0;
constexpr QRgb AccentDeep=0xff105252;   // filled accent button
constexpr QRgb Text=0xffe8fffb;
constexpr QRgb TextSoft=0xffc9eee7;
constexpr QRgb TextMuted=0xff7da9aa;
constexpr QRgb TextFaint=0xff557982;
constexpr QRgb Link=0xff7fd4ff;
constexpr QRgb Gold=0xffffd700;
constexpr QRgb Silver=0xffc0c0c0;
constexpr QRgb Bronze=0xffcd7f32;
constexpr QRgb Rust=0xffff6474;
constexpr QRgb Danger=0xffff6474;
constexpr QRgb MentionFill=0xff2b2a12;  // own-mention row
constexpr QRgb MentionEdge=0xffe6bd64;
inline QColor color(QRgb value){return QColor::fromRgba(value);}
inline QColor color(QRgb value,int alpha){auto c=QColor::fromRgba(value);c.setAlpha(alpha);return c;}
inline QString css(QRgb value){return QColor::fromRgba(value).name();}
// Style sheets name palette entries as @Name; one place owns the values.
inline QString qss(QString sheet){
    // Longer names first: @TextSoft must not be read as @Text.
    const std::pair<const char*,QRgb> names[]{{"BorderStrong",BorderStrong},{"AccentDeep",AccentDeep},{"AccentDim",AccentDim},
        {"TextMuted",TextMuted},{"TextFaint",TextFaint},{"TextSoft",TextSoft},{"Selected",Selected},{"Surface",Surface},
        {"Raised",Raised},{"Hover",Hover},{"Border",Border},{"Accent",Accent},{"Danger",Danger},{"Deep",Deep},{"Base",Base},{"Text",Text},{"Link",Link},{"Gold",Gold}};
    for(const auto& name:names)sheet.replace(QLatin1Char('@')+QLatin1String(name.first),css(name.second));
    return sheet;
}
// The colour of a role, as it is shown on the dark base: whatever was written on the network, a name stays readable.
inline QColor roleColor(const QString& hex,QRgb otherwise=Text){
    QColor c(hex);if(hex.size()!=7||!c.isValid())return color(otherwise);
    float h,s,l;c.getHslF(&h,&s,&l);if(l<.58f)c=QColor::fromHslF(h<0?0:h,s,.58f);
    return c;
}
inline social::bbcode::Theme bbcode(){return {color(TextSoft),color(Link),color(Surface)};}
// Avatar discs: saturated mid tones that hold white initials on the dark base.
inline QColor avatar(const QString& id){
    constexpr QRgb tones[]{0xff1f8a78,0xff2b7fb0,0xff6a62c4,0xffa9703a,0xff3f9156,0xffb0527e,0xff8a8f2e,0xff2f8f9c};
    const auto digest=QCryptographicHash::hash(id.toUtf8(),QCryptographicHash::Sha256);
    return QColor::fromRgba(tones[static_cast<quint8>(digest[0])%8]);
}
}
}
