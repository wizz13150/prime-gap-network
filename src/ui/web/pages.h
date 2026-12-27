#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <functional>
#include <memory>

class QWidget;

namespace pgn::web {

class AuditSurface {
public:
    virtual ~AuditSurface() = default;

    std::function<void()> onReady, onPreview;
    std::function<void(QString)> onError;
    std::function<void(QJsonArray)> onWatched;
    std::function<void(QJsonObject)> onAtlas;

    virtual QWidget* widget() = 0;
    virtual void start(const QString& assets, const QString& cache, const QString& loader, const QString& entry) = 0;
    virtual void setPrewarming(bool) = 0;
    virtual void suspend() = 0;
    virtual void present(const QJsonObject&) = 0;
    virtual void preview(const QJsonObject&) = 0;
    virtual void project(const QJsonObject&) = 0;
};

class LensSurface {
public:
    virtual ~LensSurface() = default;

    virtual QWidget* widget() = 0;
    virtual void start() = 0;
    virtual void runJavaScript(const QString&) = 0;
    virtual QByteArray pageBytes() const = 0;
};

struct LensCallbacks {
    std::function<void(const QJsonObject&)> onMessage;
    std::function<void()> onReady;
};

class Pages {
public:
    virtual ~Pages() = default;
    virtual void initialize() const = 0;
    virtual AuditSurface* auditSurface(QWidget* parent) const = 0;
    virtual std::unique_ptr<LensSurface> lensSurface(QWidget* parent, LensCallbacks) const = 0;
};

inline constexpr unsigned PagesVersion = 1;
using PagesFactory = const Pages* (*)(unsigned);

// Only called before QApplication, by a process that wants web pages.
void loadPages();
// The parent owns the returned surface through its widget.
AuditSurface* createAuditSurface(QWidget* parent);
std::unique_ptr<LensSurface> createLensSurface(QWidget* parent, LensCallbacks);
bool pagesAvailable();

}
