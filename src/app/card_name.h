#pragma once

#include <QRegularExpression>
#include <QString>

namespace pgn::app {

// "NVIDIA GeForce RTX 3090" -> "RTX 3090", "AMD Radeon RX 7900 XTX" -> "RX 7900 XTX", "Intel(R) Arc(TM) A770 Graphics" -> "Arc A770"
inline QString shortCardName(QString name)
{
    static const QRegularExpression maker(QStringLiteral("\\b(?:NVIDIA|GeForce|AMD|Radeon|Intel|Graphics)\\b|\\((?:R|TM)\\)"));
    return name.remove(maker).simplified();
}

} // namespace pgn::app
