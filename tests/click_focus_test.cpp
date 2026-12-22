// A click leaves no button outlined; the keyboard still shows where it is (src/ui/click_focus.h).
#include "ui/click_focus.h"
#include <QApplication>
#include <QDialog>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QVBoxLayout>
#include <iostream>

static int failures = 0;
static void check(bool okay, const char* what) { if (!okay) { ++failures; std::cerr << "FAIL " << what << '\n'; } }
static void click(QWidget* w) {
    const QPointF at(w->rect().center());
    for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent e(type, at, w->mapToGlobal(at), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(w, &e);
    }
    QApplication::processEvents();
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.installEventFilter(new pgn::ui::ClickFocus(&app));
    QWidget window;
    auto* box = new QVBoxLayout(&window);
    auto* field = new QLineEdit;
    auto* button = new QPushButton("Button");
    auto* toggle = new QPushButton("Switch");
    toggle->setCheckable(true);
    auto* label = new QLabel("Network");
    label->setFocusPolicy(Qt::StrongFocus);
    for (QWidget* w : {static_cast<QWidget*>(field), static_cast<QWidget*>(button), static_cast<QWidget*>(toggle), static_cast<QWidget*>(label)}) box->addWidget(w);
    window.show();
    window.activateWindow();
    QApplication::processEvents();
    int clicks = 0, finished = 0;
    QObject::connect(button, &QPushButton::clicked, [&] { ++clicks; });
    QObject::connect(field, &QLineEdit::editingFinished, [&] { ++finished; });
    field->setFocus();
    field->setText("typed");
    button->setFocus(Qt::MouseFocusReason);
    click(button);
    check(clicks == 1, "the click itself is kept");
    check(finished == 1, "the field left by the click is still taken into account");
    check(window.focusWidget() != button, "a clicked button keeps no outline");
    toggle->setFocus(Qt::MouseFocusReason);
    click(toggle);
    check(toggle->isChecked() && window.focusWidget() != toggle, "a switch turns and keeps no outline");
    label->setFocus(Qt::MouseFocusReason);
    click(label);
    check(window.focusWidget() != label, "a label used as a button keeps no outline");
    button->setFocus(Qt::TabFocusReason);
    QApplication::processEvents();
    check(window.focusWidget() == button, "the keyboard still shows where it is");
    // The click opens another window: coming back shows no outline either.
    QDialog other(&window);
    QObject::connect(button, &QPushButton::clicked, &other, [&] { other.show(); other.activateWindow(); });
    click(button);
    other.close();
    window.activateWindow();
    QApplication::processEvents();
    check(clicks == 2 && window.focusWidget() != button, "no outline after the window it opened is closed");
    field->setFocus();
    click(field);
    check(window.focusWidget() == field, "a field keeps the focus: one types in it");
    std::cout << (failures ? "FAILED " : "PASS ") << failures << '\n';
    return failures != 0;
}
