#pragma once
// How many Light Miners the owner of a full node accepts on this computer. The engine reads the file again while the
// node runs (light_frames.py, OwnerLimit): nothing restarts, and the Light Miners already here keep their place.

#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QSaveFile>
#include <optional>

namespace pgn::ui {
inline constexpr int LightMinerPlacesMost = 64;  // light_frames.py, MAX_LIGHT_PEERS
// The rings above count every connection of a node: 96 (node_load.py, WORK_INBOUND_PLACES). Alex, 25 Dec 2026: "96 places,
// alors qu'en bas, tu nous demandes de choisir jusqu'a 64". The row says which part of the ring the choice is about.
inline constexpr int NodeConnections = 96;

inline QString lightMinerLimitPath(const QString& directory) { return QDir(directory).filePath("light-miners.json"); }

inline std::optional<int> readLightMinerLimit(const QString& directory)
{
    QFile file(lightMinerLimitPath(directory));
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto kept = QJsonDocument::fromJson(file.read(1024)).object();
    const auto most = kept.value("most");
    if (kept.value("schema") != "PGN_LIGHT_MINERS_V1" || !most.isDouble()) return {};
    const int value = most.toInt(-1);
    return value >= 0 && value <= LightMinerPlacesMost ? std::optional{value} : std::nullopt;
}

inline bool saveLightMinerLimit(const QString& directory, std::optional<int> most)
{
    const auto path = lightMinerLimitPath(directory);
    if (!most) return !QFile::exists(path) || QFile::remove(path);
    QSaveFile file(path);
    if (!QDir().mkpath(directory) || !file.open(QIODevice::WriteOnly)) return false;
    file.write(QJsonDocument(QJsonObject{{"schema", "PGN_LIGHT_MINERS_V1"}, {"most", *most}}).toJson(QJsonDocument::Compact));
    return file.commit();
}

class LightMinerLimitRow final : public QWidget {
public:
    LightMinerLimitRow(const QString& directory, QWidget* parent) : QWidget(parent), directory_(directory)
    {
        setObjectName("pgn-light-miner-limit");
        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(24, 0, 24, 16);
        row->setSpacing(10);
        auto* label = new QLabel(QStringLiteral("Connections for Light Miners"), this);
        choice_ = new QComboBox(this);
        choice_->setObjectName("pgn-light-miner-limit-choice");
        choice_->setAccessibleName(label->text());
        label->setBuddy(choice_);
        choice_->addItem(QStringLiteral("Automatic, up to %1 of %2").arg(LightMinerPlacesMost).arg(NodeConnections), -1);
        for (const int most : {48, 32, 24, 12, 6}) choice_->addItem(QStringLiteral("At most %1 of %2").arg(most).arg(NodeConnections), most);
        choice_->addItem(QStringLiteral("None"), 0);
        note_ = new QLabel(this);
        note_->setObjectName("pgn-light-miner-limit-note");
        row->addWidget(label);
        row->addWidget(choice_);
        row->addWidget(note_, 1);
        show(readLightMinerLimit(directory_));
        QObject::connect(choice_, &QComboBox::activated, this, [this] { keep(); });
    }

private:
    void show(std::optional<int> most)
    {
        int index = choice_->findData(most.value_or(-1));
        if (index < 0) {
            choice_->addItem(QStringLiteral("At most %1 of %2").arg(*most).arg(NodeConnections), *most);
            index = choice_->count() - 1;
        }
        choice_->setCurrentIndex(index);
        explain();
    }
    void explain()
    {
        const int most = choice_->currentData().toInt();
        note_->setText(most < 0 ? QStringLiteral("%1 always stay free for full nodes. Your node measures what this computer can hold.").arg(NodeConnections - LightMinerPlacesMost)
                       : most   ? QStringLiteral("Those already connected keep their place.")
                                : QStringLiteral("New Light Miners go to the other nodes."));
    }
    void keep()
    {
        const int most = choice_->currentData().toInt();
        if (saveLightMinerLimit(directory_, most < 0 ? std::nullopt : std::optional{most})) return explain();
        show(readLightMinerLimit(directory_));
        note_->setText(QStringLiteral("The choice could not be saved on this computer."));
    }

    const QString directory_;
    QComboBox* choice_{};
    QLabel* note_{};
};
} // namespace pgn::ui
