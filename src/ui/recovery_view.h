#pragma once

#include "ui/recovery_state.h"

#include <QWidget>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace pgn::ui {

class RecoveryView final : public QWidget {
public:
    struct Actions {
        // A synchronous, read-only projection of data already available to the caller.
        // Called for a valid selection; return absent fields until they are known.
        std::function<RecoveryPlan(const RecoveryState&, const RecoverySelection&)> preview;
        std::function<void(const RecoverySelection&)> start;
        std::function<void()> stop;
        std::function<void()> refresh;
        std::function<void()> resume; // Continue the saved job independently of the current draft.
        std::function<void()> turnOff;
    };

    explicit RecoveryView(Actions actions = {}, QWidget* parent = nullptr);
    ~RecoveryView() override;

    // Feed authoritative snapshots on the GUI thread. The screen never mutates recovery state.
    void present(RecoveryState state);

    bool dashboardAnimating() const;
    bool selectionAnimating() const;
    void holdDashboard(int milliseconds);
    void holdSelection(int milliseconds);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    struct Display;
    std::unique_ptr<Display> display_;
};

// The extra corpus of another computer of this person, as that computer says it.
struct LinkedCorpus {
    QString name;
    bool online{};
    QString state;  // On, Starting, Folder unavailable; empty when that computer does not keep the lists
    QString said() const { return online || state.isEmpty() ? state : QStringLiteral("Not connected"); }
    std::optional<std::uint64_t> lists, audited;
    bool operator==(const LinkedCorpus&) const = default;
};

// Shown in the place of Recovery while this full node does not keep the extra corpus.
class RecoverySetupView final : public QWidget {
public:
    RecoverySetupView(std::function<void()> chooseFolder, std::function<void()> turnOn, QWidget* parent = nullptr);
    // `problem`: why this folder cannot be used; empty when it can.
    void present(const QString& folder, std::optional<std::uint64_t> freeBytes, const QString& problem);
    // The other computers of this person that keep it: nobody should think it is lost because it is off here.
    void presentLinked(const std::vector<LinkedCorpus>& computers);

private:
    std::vector<LinkedCorpus> linked_;
    QVBoxLayout* others_;
    QLabel *folder_, *space_, *problem_;
    QPushButton* turnOn_;
};
}
