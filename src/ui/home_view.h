#pragma once

#include "ui/home_state.h"

#include <QWidget>
#include <functional>
#include <memory>
#include <span>

namespace pgn::ui {

class HomeSummary final : public QWidget {
public:
    explicit HomeSummary(QWidget* parent = nullptr);
    ~HomeSummary() override;
    void present(const HomeState& state, HomeMode effectiveMode);
private:
    struct Display;
    std::unique_ptr<Display> d_;
};

class HomeView final : public QWidget {
public:
    struct Actions {
        std::function<void()> refresh;
        std::function<void(HomePeriod)> period;
        std::function<void(HomeMode)> mode;
        std::function<void(HomeDestination, const QString& id)> open;
    };

    explicit HomeView(Actions actions = {}, QWidget* parent = nullptr);
    ~HomeView() override;
    // Install a complete reading immediately. While the caller refreshes, the
    // view keeps its last committed reading and its original date on screen.
    void present(HomeState state, std::span<const HomeEvent> events = {});
    void setRefreshing(const QString& step); // Empty when the read ends.
    void setMode(HomeMode preference);       // Restore a stored preference.
    HomeMode mode() const;
    HomeMode effectiveMode() const;
    void showAllNews();
    int newsRows() const;
    void setReducedMotion(bool value);       // In addition to the system preference.
    int activeAnimations() const;
    quint64 animationFrames() const;
    void holdAnimations(int milliseconds);
    std::function<void()> onVisibility;

protected:
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void changeEvent(QEvent*) override;

private:
    struct Display;
    std::unique_ptr<Display> d_;
};
}
