#pragma once

#include "ui/recovery_state.h"

#include <QWidget>
#include <functional>
#include <memory>
#include <optional>

class QLabel;
class QPushButton;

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

// Shown in the place of Recovery while this full node does not keep the extra corpus.
class RecoverySetupView final : public QWidget {
public:
    RecoverySetupView(std::function<void()> chooseFolder, std::function<void()> turnOn, QWidget* parent = nullptr);
    // `problem`: why this folder cannot be used; empty when it can.
    void present(const QString& folder, std::optional<std::uint64_t> freeBytes, const QString& problem);

private:
    QLabel *folder_, *space_, *problem_;
    QPushButton* turnOn_;
};
}
