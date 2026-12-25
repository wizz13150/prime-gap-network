#pragma once

#include "ui/home_state.h"

#include <QJsonObject>
#include <QWidget>
#include <functional>
#include <memory>

class QLabel;

namespace pgn::ui {

class HomeSummary final : public QWidget {
public:
    explicit HomeSummary(QWidget* parent = nullptr);
    void present(const HomeState& state, HomeMode mode);
private:
    QLabel *mode_{}, *work_{}, *chain_{}, *age_{};
};

// Home is one local page (assets/audit3d/home.html). It draws and moves; every figure it shows comes from present().
class HomeView final : public QWidget {
public:
    struct Actions {
        std::function<void()> refresh;
        std::function<void(HomeMode)> mode;
        std::function<void(const QString& target, const QString& id)> open;
    };

    explicit HomeView(Actions actions = {}, QWidget* parent = nullptr);
    ~HomeView() override;
    // The whole reading each time. Its "chain" part, the largest, goes to the page only when it changed.
    void present(QJsonObject reading);
    void setMode(HomeMode preference); // Restore a stored preference, before the first reading.
    HomeMode mode() const { return mode_; }
    // Load the page before it is seen. `ready` is called once it shows its first reading, or cannot.
    void warm(std::function<void()> ready);
    std::function<void()> onVisibility;

protected:
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void changeEvent(QEvent*) override;

private:
    struct Page;
    void start();
    void settled();
    Actions actions_;
    std::unique_ptr<Page> page_;
    QLabel* message_{};
    QJsonObject reading_;
    QJsonValue sent_;       // the chain part the page holds
    HomeMode mode_{HomeMode::Auto};
    bool started_{}, loaded_{}, quiet_{true};
    std::function<void()> ready_;
};
}
