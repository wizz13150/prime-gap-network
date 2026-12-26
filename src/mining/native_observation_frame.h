#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <optional>

namespace pgn::mining {
struct NativeObservationFrame {
    QJsonObject packet; // Manifest and provenance remain declarations.
    qint64 offset{},nextOffset{};
    QByteArray chunk;
    std::optional<qint64> pendingBytes; // Absent means unknown.
};

NativeObservationFrame decodeNativeObservationFrame(const QByteArray& document);
}
