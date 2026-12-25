#pragma once

#include "ui/miner_sheet.h"

#include <memory>

namespace pgn::ui {

// The page assets/audit3d/miner.html in the web component of the system.
class MinerPage final : public MinerSheet {
public:
    explicit MinerPage(QWidget* parent = nullptr);
    ~MinerPage() override;
    void warm() override;
    bool usable() const override { return usable_; }
    void present(const QJsonObject& packet) override;
    void place(const QRect& sheet, const QRect& seen) override;
    void cover(const QRect& sheet, const QRect& seen) override;

private:
    struct Page;
    std::unique_ptr<Page> page_;
    bool started_{}, loaded_{}, usable_{true}, covers_{};
    QRect sheet_, seen_;
};

}
