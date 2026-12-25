#include "gallery/catalog.h"
#include "gallery/scene.h"
#include "ui/panel_style.h"
#include "ui/render/horizon_workspace_style.h"

#include <QApplication>
#include <QDir>
#include <QFont>
#include <QFrame>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QVBoxLayout>
#include <iterator>

namespace gallery {

Scene* horizonScene(int number);

namespace {

QString animationCode(int number)
{
    return QString::number(number) + ((number == 1 || number == 10 || number == 48) ? "B" : "A");
}

QString sceneNote(int number)
{
    switch (number) {
    case 25: return QStringLiteral("Ce mouvement est joué sur le graphe réseau du Wallet.");
    case 31: return QStringLiteral("Partielle · Le solde et sa cause sont affichés. Le type de récompense manque pour la rosette.");
    case 37: return QStringLiteral("Partielle · Le cadenas et la fin de la sauvegarde sont animés. La relecture n’a pas d’étape distincte.");
    case 41: return QStringLiteral("Les versements et les compteurs bougent. Le niveau maximal d’un pot est inconnu.");
    default: return {};
    }
}

Scene* makeScene(int number)
{
    for (const auto factory : {horizonScene, chainNetworkScene, miningToolsScene, walletSocialScene, numberLensScene})
        if (auto* scene = factory(number)) return scene;
    return nullptr;
}

class Gallery final : public QWidget {
public:
    Gallery()
    {
        setWindowTitle(QStringLiteral("PGN Horizon · Galerie des animations"));
        setObjectName("animationGallery");
        setStyleSheet("QWidget#animationGallery { background:#010b10; }");
        setMinimumSize(720, 470);
        resize(1360, 850);

        auto* body = new QHBoxLayout(this);
        body->setContentsMargins(0, 0, 0, 0);
        body->setSpacing(0);

        auto* sidebar = new QFrame(this);
        sidebar->setObjectName("gallerySidebar");
        sidebar->setMinimumWidth(295);
        sidebar->setMaximumWidth(360);
        sidebar->setStyleSheet(pgn::ui::dataPanelStyle() + HorizonWorkspaceControlStyle() + QStringLiteral(R"QSS(
            QFrame#gallerySidebar { background:#061820; border-right:1px solid #1a3945; }
            QListWidget { background:transparent; color:#c9eee7; border:0; outline:0; }
            QListWidget::item { padding:6px 9px; border-left:3px solid transparent; }
            QListWidget::item:hover { background:#0b2932; }
            QListWidget::item:selected { background:#0d393d; color:#edfffb; border-left:3px solid #69efc5; }
            QListWidget::item:disabled { background:#061820; color:#92b9c3; }
            QFrame#gallerySidebar QPushButton { font:600 13px 'Segoe UI'; }
        )QSS"));
        body->addWidget(sidebar);
        auto* nav = new QVBoxLayout(sidebar);
        nav->setContentsMargins(14, 17, 14, 14);
        nav->setSpacing(10);
        auto* heading = new QLabel(QStringLiteral("Galerie des animations"), sidebar);
        heading->setStyleSheet("color:#e8fffb;font:600 19px 'Segoe UI';");
        nav->addWidget(heading);

        list_ = new QListWidget(sidebar);
        list_->setAccessibleName(QStringLiteral("Animations par onglet"));
        list_->setSelectionMode(QAbstractItemView::SingleSelection);
        list_->setWordWrap(true);
        list_->setTextElideMode(Qt::ElideNone);
        list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        populate();
        nav->addWidget(list_, 1);
        all_ = new QPushButton(QStringLiteral("Tout jouer"), sidebar);
        all_->setCheckable(true);
        nav->addWidget(all_);

        auto* right = new QVBoxLayout;
        right->setContentsMargins(0, 0, 0, 0);
        right->setSpacing(0);
        body->addLayout(right, 1);
        title_ = new QLabel(this);
        title_->setStyleSheet("background:#071820;color:#e8fffb;font:600 20px 'Segoe UI';padding:13px 22px;border-bottom:1px solid #1a3945;");
        title_->setWordWrap(true);
        right->addWidget(title_);

        stage_ = new QScrollArea(this);
        stage_->setObjectName("galleryStage");
        stage_->setAccessibleName(QStringLiteral("Scène Horizon"));
        stage_->setFrameShape(QFrame::NoFrame);
        stage_->setAlignment(Qt::AlignCenter);
        auto stagePalette = palette();
        stagePalette.setColor(QPalette::Window, QColor("#010b10"));
        stagePalette.setColor(QPalette::Base, QColor("#010b10"));
        stagePalette.setColor(QPalette::WindowText, QColor("#c9eee7"));
        stagePalette.setColor(QPalette::Text, QColor("#c9eee7"));
        stage_->setPalette(stagePalette);
        stage_->viewport()->setAutoFillBackground(true);
        right->addWidget(stage_, 1);

        auto* footer = new QFrame(this);
        footer->setObjectName("galleryFooter");
        footer->setStyleSheet(pgn::ui::dataPanelStyle() + HorizonWorkspaceControlStyle() + QStringLiteral(R"QSS(
            QFrame#galleryFooter { background:#071820; border-top:1px solid #1a3945; }
            QFrame#galleryFooter QPushButton { font:600 13px 'Segoe UI'; }
            QFrame#galleryFooter QPushButton:checked { color:#010b10; background:#69efc5; }
        )QSS"));
        auto* controls = new QVBoxLayout(footer);
        controls->setContentsMargins(22, 14, 22, 15);
        controls->setSpacing(9);
        auto* buttons = new QHBoxLayout;
        replay_ = new QPushButton(QStringLiteral("Rejouer"), footer);
        replay_->setToolTip(QStringLiteral("Rejouer la scène (Espace)"));
        slow_ = new QPushButton(QStringLiteral("Au ralenti"), footer);
        slow_->setCheckable(true);
        slow_->setToolTip(QStringLiteral("Rejouer et lire quatre fois plus lentement"));
        auto* next = new QPushButton(QStringLiteral("Suivante"), footer);
        next->setToolTip(QStringLiteral("Passer à l’animation suivante (↓)"));
        for (auto* button : {replay_, slow_, next}) buttons->addWidget(button);
        buttons->addStretch();
        controls->addLayout(buttons);
        trigger_ = new QLabel(footer);
        trigger_->setWordWrap(true);
        trigger_->setStyleSheet("font:14px 'Segoe UI';color:#c9eee7;");
        controls->addWidget(trigger_);
        note_ = new QLabel(footer);
        note_->setWordWrap(true);
        note_->setStyleSheet("font:13px 'Segoe UI';color:#ffcb83;");
        controls->addWidget(note_);
        right->addWidget(footer);

        connect(list_, &QListWidget::currentItemChanged, this, [this] { showCurrent(); });
        connect(replay_, &QPushButton::clicked, this, [this] { showCurrent(); });
        connect(slow_, &QPushButton::toggled, this, [this] { showCurrent(); });
        connect(next, &QPushButton::clicked, this, [this] { selectRelative(1); });
        connect(all_, &QPushButton::toggled, this, [this](bool on) {
            all_->setText(on ? QStringLiteral("Arrêter l’enchaînement") : QStringLiteral("Tout jouer"));
            if (!on) return;
            if (list_->currentItem() == entries_.first()) showCurrent();
            else list_->setCurrentItem(entries_.first());
        });
        qApp->installEventFilter(this);
        list_->setCurrentItem(entries_.first());
        list_->setFocus();
    }

    // For the review: every scene, or the ones named, at a few instants of its real playing, as pictures.
    void shots(const QString& folder, const QList<int>& wanted)
    {
        folder_ = folder;
        for (auto* item : entries_) if (wanted.isEmpty() || wanted.contains(item->data(Qt::UserRole).toInt())) waiting_.append(item);
        nextShot();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() != QEvent::KeyPress) return false;
        const auto* widget = qobject_cast<QWidget*>(watched);
        if (!widget || widget->window() != this || qobject_cast<const QLineEdit*>(widget) ||
            qobject_cast<const QPlainTextEdit*>(widget) || qobject_cast<const QTextEdit*>(widget)) return false;
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->modifiers() != Qt::NoModifier) return false;
        switch (key->key()) {
        case Qt::Key_Up: selectRelative(-1); return true;
        case Qt::Key_Down: selectRelative(1); return true;
        case Qt::Key_Space: if (!key->isAutoRepeat()) showCurrent(); return true;
        default: return false;
        }
    }

private:
    void populate()
    {
        QStringList groups;
        for (const auto& entry : catalog) {
            const auto group = QString::fromUtf8(entry.group);
            if (!groups.contains(group)) groups.append(group);
        }
        for (const auto& group : groups) {
            auto* header = new QListWidgetItem(group, list_);
            header->setFlags(Qt::NoItemFlags);
            header->setFont(QFont(QStringLiteral("Segoe UI"), 10, QFont::DemiBold));
            for (std::size_t i = 0; i < std::size(catalog); ++i) {
                const auto& entry = catalog[i];
                if (group != QString::fromUtf8(entry.group)) continue;
                const int number = int(i) + 1;
                auto* item = new QListWidgetItem(animationCode(number) + QStringLiteral(" · ") + QString::fromUtf8(entry.name), list_);
                item->setData(Qt::UserRole, number);
                item->setToolTip(QString::fromUtf8(entry.name));
                entries_.append(item);
            }
        }
    }

    void nextShot()
    {
        if (waiting_.isEmpty()) return qApp->quit();
        auto* item = waiting_.takeFirst();
        if (list_->currentItem() == item) showCurrent(); else list_->setCurrentItem(item);
        static constexpr int instants[]{180, 450, 900, 1500, 2300, 3400};
        for (const int ms : instants)
            QTimer::singleShot(ms, this, [this, item, ms] {
                if (auto* scene = stage_->widget()) scene->grab().save(QString("%1/%2-%3.png").arg(folder_).arg(item->data(Qt::UserRole).toInt(), 2, 10, QChar('0')).arg(ms, 4, 10, QChar('0')));
                if (ms == instants[std::size(instants) - 1]) nextShot();
            });
    }

    void selectRelative(int offset)
    {
        const auto count = entries_.size();
        const auto index = entries_.indexOf(list_->currentItem());
        list_->setCurrentItem(entries_.at((index + offset + count) % count));
        list_->scrollToItem(list_->currentItem());
    }

    void advance()
    {
        if (!all_->isChecked()) return;
        if (list_->currentItem() == entries_.last()) all_->setChecked(false);
        else selectRelative(1);
    }

    void showCurrent()
    {
        const auto* item = list_->currentItem();
        if (!item || !item->data(Qt::UserRole).isValid()) return;
        const int number = item->data(Qt::UserRole).toInt();
        title_->setText(item->text());
        trigger_->setText(QString::fromUtf8(catalog[number - 1].trigger));
        const auto detail = sceneNote(number);
        note_->setText(detail);
        note_->setVisible(!detail.isEmpty());
        if (auto* old = stage_->takeWidget()) {
            old->hide();
            old->setParent(stage_);
            old->deleteLater();
        }

        auto* scene = makeScene(number);
        replay_->setEnabled(scene);
        slow_->setEnabled(scene);
        if (!scene) {
            auto* message = new QLabel(QStringLiteral("Cette animation est indisponible dans la galerie."));
            message->setStyleSheet("color:#92b9c3;font:15px 'Segoe UI';padding:18px;");
            note_->setText(detail.isEmpty() ? QStringLiteral("Le composant ne peut pas être joué avec les données d’essai disponibles.") : detail);
            note_->show();
            stage_->setWidget(message);
            message->adjustSize();
            QTimer::singleShot(1100, message, [this, message] { if (stage_->widget() == message) advance(); });
            return;
        }

        scene->setPalette(stage_->palette());
        scene->setAutoFillBackground(true);
        if (QList{30, 36, 39, 40, 48}.contains(number)) // these wear the style of the window that holds them
            scene->setStyleSheet(pgn::ui::dataPanelStyle() + HorizonWorkspaceControlStyle());
        stage_->setWidget(scene);
        if (scene->layout()) scene->layout()->activate();
        scene->resize(scene->sizeHint().expandedTo(scene->minimumSizeHint()).expandedTo(scene->minimumSize()));
        QTimer::singleShot(0, scene, [this, scene] {
            if (stage_->widget() != scene) return;
            scene->start(slow_->isChecked() ? 4 : 1, [this, scene] { if (stage_->widget() == scene) advance(); });
        });
    }

    QList<QListWidgetItem*> entries_, waiting_;
    QString folder_;
    QListWidget* list_{};
    QLabel *title_{}, *trigger_{}, *note_{};
    QScrollArea* stage_{};
    QPushButton *replay_{}, *slow_{}, *all_{};
};

}  // namespace
}  // namespace gallery

int main(int argc, char** argv)
{
    QStandardPaths::setTestModeEnabled(true);
    static QTemporaryDir sandbox(QDir::temp().filePath(QStringLiteral("pgn-animation-gallery-XXXXXX")));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    if (sandbox.isValid()) {
        for (const auto scope : {QSettings::UserScope, QSettings::SystemScope})
            QSettings::setPath(QSettings::IniFormat, scope, sandbox.path());
        qputenv("PGN_HORIZON_HOME", sandbox.path().toUtf8());
#ifdef Q_OS_WIN
        qputenv("WEBVIEW2_USER_DATA_FOLDER", QDir::toNativeSeparators(sandbox.filePath("webview2")).toUtf8());
        qunsetenv("WEBVIEW2_BROWSER_EXECUTABLE_FOLDER");
        qputenv("WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS",
                "--disable-background-networking --disable-component-update --disable-sync --no-pings "
                "--no-proxy-server --host-resolver-rules=\"MAP * ~NOTFOUND\"");
#endif
    }
    QApplication app(argc, argv);
    if (!sandbox.isValid()) {
        QMessageBox::critical(nullptr, QStringLiteral("Galerie des animations"),
                              QStringLiteral("Impossible de créer le dossier temporaire de la galerie."));
        return 1;
    }
    app.setOrganizationName(QStringLiteral("PGN Animation Gallery"));
    app.setApplicationName(QStringLiteral("PGN Animation Gallery"));
    app.setFont(QFont(QStringLiteral("Segoe UI"), 10));
    app.setWindowIcon(QIcon(QStringLiteral(":/frontier/app-icon.png")));

    gallery::Gallery window;
    const auto available = window.screen()->availableGeometry().size();
    window.resize(window.size().boundedTo(available - QSize(40, 65)));
    window.show();
    if (const auto at = app.arguments().indexOf("--shots"); at > 0 && at + 1 < app.arguments().size()) {
        QList<int> wanted;
        for (const auto& one : app.arguments().mid(at + 2)) wanted.append(one.toInt());
        window.shots(app.arguments().at(at + 1), wanted);
    }
    return app.exec();
}
