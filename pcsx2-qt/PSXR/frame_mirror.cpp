// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR display: copied from Azahar VR src/citra_qt/frame_mirror.cpp (release/v1.6.0-rc3 c00087c07).

// AzaharFrame: see frame_mirror.h.

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

#include <QAbstractButton>
#include <QApplication>
#include <QDialog>
#include <QEvent>
#include <QHeaderView>
#include <QFont>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QStatusBar>
#include <QStringList>
#include <QStyleHints>
#include <QToolBar>
#include <QTreeView>
#include <QWidget>
#include <QWindow>
// AzaharFrame keyboard: the widgets that take typed text
#include <QAbstractItemView>
#include <QListView>
#include <QTableView>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <fmt/format.h>

#include "frame_flat_dialog.h" // AzaharFrame flatdialog
#include "frame_mirror.h"
#include "frame_offscreen.h" // AzaharFrame stall
#include "frame_log.h"       // PSXR: Azahar's LOG_INFO on PCSX2's console
#include "PsxrDesktop.h"     // PSXR: Window Scale from the store
#include "vr/settings_keys.h"
#include "vr/settings_store.h"

QT_BEGIN_NAMESPACE
// QtGui's entry points for synthetic input (exported for QtTest, which declares them
// the same way in qtestmouse.h / qtestwheel.h / qtestkeyboard.h). They go through
// QWindowSystemInterface, so Qt handles them as real input: enter/leave, popups
// grabbing the mouse, double-click detection, context menus, modal blocking.
Q_GUI_EXPORT void qt_handleMouseEvent(QWindow* window, const QPointF& local,
                                      const QPointF& global, Qt::MouseButtons state,
                                      Qt::MouseButton button, QEvent::Type type,
                                      Qt::KeyboardModifiers mods, int timestamp);
Q_GUI_EXPORT void qt_handleWheelEvent(QWindow* window, const QPointF& local,
                                      const QPointF& global, QPoint pixelDelta,
                                      QPoint angleDelta, Qt::KeyboardModifiers mods,
                                      Qt::ScrollPhase phase);
Q_GUI_EXPORT void qt_handleKeyEvent(QWindow* w, QEvent::Type t, int k,
                                    Qt::KeyboardModifiers mods, const QString& text,
                                    bool autorep, ushort count);
QT_END_NAMESPACE

namespace {

// The image of the panel stays under the size SteamVR on the Frame shows unscaled.
#ifdef AZAHARVR_QUEST
constexpr int kMaxPixels = 1920;
#else
constexpr int kMaxPixels = 3400;
#endif
// Dialogs get a title strip drawn above them (the window manager's is not in the image).
constexpr int kTitleHeight = 28;
// AzaharFrame popups: the close button at the right end of that strip.
constexpr int kCloseWidth = 40;
constexpr int kCaptureMs = 33; // at most 30 captures a second
// Window Scale: the panel grows by this much of the scale's excess over 100 % (at 150 %: 30 %
// wider, at 200 %: 50 %), because the window would otherwise be too small to use; a dialog that does not fit
// the window grows it further, up to kMaxPanelScale times the placed width and not taller
// than kMaxPanelHeight times it. The image is about kBasePixels wide at 100 % (2.75 pixels per
// pixel of the 1056 px window), more with the square root of the panel's growth.
constexpr double kPanelGrowth = 0.6;
constexpr float kMaxPanelScale = 1.5f;
constexpr float kMaxPanelHeight = 1.1f;
#ifdef AZAHARVR_QUEST
constexpr double kBasePixels = 1440.0;
#else
constexpr double kBasePixels = 2904.0;
#endif
constexpr QSize kMinWindow{480, 320};
// AzaharFrame gamelist: how often the game list's rule is checked (ListNavAllowed), and the
// start-drag distance in VR as a share of the window's width (26 pixels at 1056).
constexpr int kListNavMs = 100;
constexpr double kDragFraction = 0.025;

bool IsDialogLike(const QWidget* w) {
    const Qt::WindowType type = w->windowType();
    return type == Qt::Dialog || type == Qt::Window || type == Qt::Tool || type == Qt::Sheet;
}

// PSXR: PCSX2's game window, a top-level QWindowContainer of its DisplaySurface when it renders
// to a window of its own (Azahar's GRenderWindow).
bool IsRenderWindow(const QWidget* w) {
    return w->inherits("QWindowContainer");
}

// PSXR: GameListModel::Column_Title, the column a row's name is in.
constexpr int kTitleColumn = 2;

// PSXR: PCSX2's game list (pcsx2-qt/GameList/GameListWidget), Azahar's GameList.
QWidget* GameListWidgetOf(const QWidget* main) {
    for (QWidget* w : main->findChildren<QWidget*>()) {
        if (w->inherits("GameListWidget")) {
            return w;
        }
    }
    return nullptr;
}

} // namespace

// The XR thread's handle on the mirror: outlives it, so a late event is dropped.
struct FrameMirrorInbox {
    std::mutex mutex;
    FrameMirror* owner = nullptr;
};

bool FrameMirror::Wanted() {
    return qEnvironmentVariable("AZAHARFRAME_VR_PICKER") != QStringLiteral("1");
}

FrameMirror::FrameMirror(QWidget* main_window) : QObject(main_window), main(main_window) {
    const QStringList size = qEnvironmentVariable("AZAHARFRAME_MIRROR_SIZE").split(QLatin1Char('x'));
    if (size.size() == 2 && size[0].toInt() >= 640 && size[1].toInt() >= 400) {
        window_size = QSize(size[0].toInt(), size[1].toInt());
    }
    bool ok = false;
    const double env_scale = qEnvironmentVariable("AZAHARFRAME_MIRROR_SCALE").toDouble(&ok);
    if (ok && env_scale >= 1.0 && env_scale <= 8.0) {
        scale = env_scale;
    }
    log_layout = qEnvironmentVariableIntValue("AZAHARFRAME_MIRROR_LOG_LAYOUT") != 0;
    clock.start();
    since_capture.start();
    capture_timer.setSingleShot(true);
    connect(&capture_timer, &QTimer::timeout, this, [this] { Capture(); });
    refresh_timer.setInterval(1000);
    connect(&refresh_timer, &QTimer::timeout, this, [this] { Capture(); });
    refresh_timer.start();

    // The window gets the panel's size (also on the desktop), unless maximised.
    ApplyWindowSize();
#if defined(_WIN32) || defined(__ANDROID__) // AzaharVR: native pickers are outside the VR panel;
                                            // in VR, Qt's own (as on the Frame)
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, vr_showing);
#endif
    qApp->installEventFilter(this);
    for (QWidget* w : QApplication::topLevelWidgets()) {
        KeepOffscreen(w); // AzaharFrame vrfocus: (VR is the start state)
    }

    // AzaharFrame vrqol: the in-game menu's button row, under the menu bar.
    if (auto* window = qobject_cast<QMainWindow*>(main.data())) {
        vr_bar = new QToolBar(QObject::tr("VR"), window);
        vr_bar->setObjectName(QStringLiteral("frame_vr_bar"));
        vr_bar->setMovable(false);
        vr_bar->setFloatable(false);
        vr_bar->setContextMenuPolicy(Qt::PreventContextMenu);
        vr_bar->setToolButtonStyle(Qt::ToolButtonTextOnly);
        window->addToolBar(Qt::TopToolBarArea, vr_bar);
        vr_bar->hide();
    }

    inbox = std::make_shared<FrameMirrorInbox>();
    inbox->owner = this;
    FrameXr::SetHomePanel([inbox = inbox](const FrameXr::HomePanelEvent& e) {
        std::scoped_lock lock{inbox->mutex};
        if (inbox->owner) {
            inbox->owner->Queue(e);
        }
    });
    LOG_INFO(Frontend, "xr: home panel: PSXR's window");
    StartKeyboard(); // AzaharFrame keyboard
    // AzaharFrame gamelist
    qt_drag_distance = QGuiApplication::styleHints()->startDragDistance();
    ApplyDragDistance();
    list_nav_timer.setInterval(kListNavMs);
    connect(&list_nav_timer, &QTimer::timeout, this, [this] { UpdateListNav(); });
    list_nav_timer.start();
    // A game chosen in the list (a double click with the beam, which A's double tap may also
    // be): A's double tap that comes right after it does not start the game again.
    // PSXR: PCSX2's list and grid start a game on `activated` (GameListWidget's entryActivated).
    if (QWidget* list = GameListWidgetOf(main)) {
        for (QAbstractItemView* view : list->findChildren<QAbstractItemView*>()) {
            connect(view, &QAbstractItemView::activated, this, [this] { list_game_chosen.start(); });
        }
    }
    MarkDirty();
}

FrameMirror::~FrameMirror() {
    {
        std::scoped_lock lock{inbox->mutex};
        inbox->owner = nullptr;
    }
    FrameXr::SetHomePanelListNav(false); // AzaharFrame gamelist
    FrameXr::SetHomePanel({});
    FrameXr::SetKeyboardHandler({}); // AzaharFrame keyboard
    qApp->removeEventFilter(this);
#ifdef _WIN32 // AzaharVR: Windows' own pickers again
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false);
#endif
}

void FrameMirror::SetGameRunning(bool running) {
    game_running = running;
    menu_open = false;
    Shown();
    UpdateListNav(); // AzaharFrame gamelist: at once, not on the next tick
}

void FrameMirror::SetMenuOpen(bool open) {
    menu_open = open;
    menu_window = false; // AzaharFrame tabmenu: VR's in-game menu opens on the tab menu
    Shown();
}

void FrameMirror::SetMenuWindow(bool window) {
    if (menu_window == window) {
        return;
    }
    menu_window = window;
    FrameXr::SetInGameMenuWindow(window);
    LOG_INFO(Frontend, "xr: in-game menu: {}", window ? "PSXR's window" : "the tab menu");
    Shown();
}

void FrameMirror::SetVrShowing(bool showing) {
    if (vr_showing == showing) {
        return;
    }
    vr_showing = showing;
#ifdef _WIN32 // AzaharVR: Qt's own pickers in VR (the panel draws them), Windows' own in flat
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, showing);
#endif
    if (showing) {
        // Windows that exist already (menus and dialogs shown again and again) were polished
        // before; take the hidden ones off the screen now.
        for (QWidget* w : QApplication::topLevelWidgets()) {
            KeepOffscreen(w);
        }
    } else {
        ReleaseOffscreen();
    }
    ApplyWindowSize(); // the Window Scale in VR, 100 % in flat
    ApplyDragDistance(); // AzaharFrame gamelist
    Shown();
}

QPushButton* FrameMirror::AddVrMenuButton(const QString& label, std::function<void()> callback) {
    if (!vr_bar) {
        return nullptr;
    }
    auto* button = new QPushButton(label, vr_bar);
    button->setMinimumHeight(32);
    button->setFocusPolicy(Qt::NoFocus);
    connect(button, &QPushButton::clicked, this, [callback = std::move(callback)] {
        if (callback) {
            callback();
        }
    });
    vr_bar->addWidget(button);
    return button;
}

void FrameMirror::UpdateVrBar() {
    if (vr_bar) {
        // AzaharFrame tabmenu: the tab menu has the stock buttons; the row shows only with others.
        vr_bar->setVisible(vr_showing && game_running && menu_open && !vr_bar->actions().isEmpty());
    }
}

void FrameMirror::Shown() {
    UpdateVrBar();
    // AzaharFrame popups: no menu outlives the panel it was opened on (a game starting or
    // stopping, the in-game menu, VR and flat): it is closed when the panel hides or shows.
    if (Capturing() != panel_live) {
        panel_live = Capturing();
        if (const int closed = FrameOffscreen::CloseAllPopups()) {
            LOG_INFO(Frontend, "xr: home panel {}: {} popup(s) closed",
                     panel_live ? "shown" : "hidden", closed);
        }
    }
    if (!Capturing()) {
        capture_timer.stop();
        refresh_timer.stop();
        LOG_INFO(Frontend, "xr: home panel hidden ({} captures, {} images sent, {} ms per capture)",
                 captures, published, captures ? total_cost_ms / captures : 0);
    } else {
        refresh_timer.start();
        MarkDirty();
    }
}

int FrameMirror::Timestamp() const {
    return static_cast<int>(clock.elapsed());
}

QRect FrameMirror::Near() const {
    const QRect r = main ? main->geometry() : QRect{};
    return r.adjusted(-r.width(), -r.height(), r.width(), r.height());
}

QRect FrameMirror::Canvas() const {
    if (!main) {
        return {};
    }
    // The main window, grown to hold a dialog that does not fit on it (with its title strip).
    QRect r = main->geometry();
    const QRect near = Near();
    for (QWidget* w : QApplication::topLevelWidgets()) {
        if (w != main && w->isVisible() && IsDialogLike(w) && !IsRenderWindow(w) &&
            w->geometry().intersects(near)) {
            r |= w->geometry().adjusted(-1, -kTitleHeight, 1, 1);
        }
    }
    return r;
}

// How much wider than its placed width the panel is for a Window Scale.
static double Growth(qreal s) {
    return std::min(1.0 + kPanelGrowth * (std::max(1.0, s) - 1.0),
                    static_cast<double>(kMaxPanelScale));
}

qreal FrameMirror::WindowScale() const {
    // PSXR: the store's VR/window_scale (Azahar's Settings::values.vr_window_scale).
    const PSXR::VR::SettingsStore* store = PsxrDesktop::Store();
    const double pct = store ? static_cast<double>(store->GetInt(PSXR::VR::Keys::kWindowScale,
                                                                 PSXR::VR::Keys::kWindowScaleDefault))
                             : PSXR::VR::Keys::kWindowScaleDefault;
    return std::clamp(pct / 100.0, 1.0, 2.0);
}

QSize FrameMirror::WindowSizeFor(qreal window_scale) const {
    const qreal s = std::max(1.0, window_scale);
    const qreal growth = Growth(s);
    // Even numbers, so that halves of the panel are whole pixels.
    const auto fit = [&](int v) { return static_cast<int>(2 * qRound(v * growth / s / 2.0)); };
    return QSize(fit(window_size.width()), fit(window_size.height())).expandedTo(kMinWindow);
}

float FrameMirror::PanelScale(const QSize& canvas) const {
    const qreal s = WindowScale();
    const QSize win = main ? main->size() : WindowSizeFor(s);
    const double growth = Growth(s);
    // A dialog larger than the window (the canvas is then larger): the panel grows with it.
    const double extra = std::max({1.0, static_cast<double>(canvas.width()) / win.width(),
                                   static_cast<double>(canvas.height()) / win.height()});
    double scale = growth * extra;
    scale = std::min<double>(scale, kMaxPanelScale);
    // Not taller than kMaxPanelHeight times the placed width.
    scale = std::min<double>(scale, static_cast<double>(kMaxPanelHeight) * canvas.width() /
                                        std::max(1, canvas.height()));
    return static_cast<float>(std::max(scale, 1.0));
}

qreal FrameMirror::Scale(const QSize& canvas, float panel_scale) const {
    qreal s = scale > 0.0 ? scale
                          : std::min<qreal>(kMaxPixels, kBasePixels * std::sqrt(panel_scale)) /
                                std::max(1, canvas.width());
    s = std::min(s, static_cast<qreal>(kMaxPixels) / std::max(1, canvas.width()));
    s = std::min(s, static_cast<qreal>(kMaxPixels) / std::max(1, canvas.height()));
    return s;
}

QSize FrameMirror::FlatWindowSize() const {
    // 16:9 like SteamVR's theater screen, so it shows no bars at its sides: the 100 % height,
    // wider (1252x704 by default). An even width, as in WindowSizeFor.
    const int height = window_size.height();
    return QSize(2 * qRound(height * 16.0 / 9.0 / 2.0), height);
}

void FrameMirror::RefitWindow() {
    requested_size = {};
    ApplyWindowSize();
}

bool FrameMirror::ApplyWindowSize() {
    if (!main || main->isMaximized() || main->isFullScreen()) {
        return false;
    }
    const QSize target = vr_showing ? WindowSizeFor(WindowScale()) : FlatWindowSize();
    if (target == requested_size) {
        return false; // (the window may be larger than asked: its layout has a minimum)
    }
    requested_size = target;
    main->resize(target);
    // On its screen if it fits, so Qt does not move menus and dropdowns to stay on it.
    if (const QScreen* screen = main->screen()) {
        const QRect avail = screen->availableGeometry();
        QRect r = main->geometry();
        if (r.width() <= avail.width() && r.height() <= avail.height() && !avail.contains(r)) {
            r.moveLeft(std::clamp(r.left(), avail.left(), avail.right() + 1 - r.width()));
            r.moveTop(std::clamp(r.top(), avail.top(), avail.bottom() + 1 - r.height()));
            main->move(r.topLeft() + (main->pos() - main->geometry().topLeft()));
        }
    }
    LOG_INFO(Frontend, "xr: home panel: window {}x{} asked for ({}), Window Scale {} %",
             target.width(), target.height(), vr_showing ? "VR" : "flat",
             qRound(WindowScale() * 100.0));
    return true;
}

// In VR the game list has no horizontal scroll bar. Flat keeps PCSX2's own behaviour. PSXR:
// PCSX2's table already stretches its Title and File Title columns over the width the others
// leave (GameListWidget, QHeaderView::Stretch), which Azahar's tree did here.
void FrameMirror::FitGameList() {
    QWidget* list = main ? GameListWidgetOf(main) : nullptr;
    auto* tree = list ? list->findChild<QTableView*>() : nullptr;
    if (!tree) {
        return;
    }
    if (!vr_showing) {
        if (tree->horizontalScrollBarPolicy() == Qt::ScrollBarAlwaysOff) {
            tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        }
        return;
    }
    tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
}

std::vector<QWidget*> FrameMirror::Stack() const {
    std::vector<QWidget*> windows, popups, tips;
    QWidget* const modal = QApplication::activeModalWidget();
    QWidget* const popup = QApplication::activePopupWidget();
    const QRect near = Near();
    for (QWidget* w : QApplication::topLevelWidgets()) {
        if (w == main || !w->isVisible() || w->windowType() == Qt::Desktop ||
            IsRenderWindow(w) || !w->geometry().intersects(near)) {
            continue;
        }
        switch (w->windowType()) {
        case Qt::ToolTip:
            tips.push_back(w);
            break;
        case Qt::Popup:
            popups.push_back(w);
            break;
        default:
            windows.push_back(w);
            break;
        }
    }
    // AzaharFrame popups: in the order they were shown or raised, then the modal dialog and the
    // newest popup on top.
    const auto rank = [this](QWidget* w) {
        for (std::size_t i = 0; i < raised.size(); i++) {
            if (raised[i] == w) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    std::stable_sort(windows.begin(), windows.end(),
                     [&](QWidget* a, QWidget* b) { return rank(a) < rank(b); });
    std::stable_partition(windows.begin(), windows.end(), [&](QWidget* w) { return w != modal; });
    std::stable_partition(popups.begin(), popups.end(), [&](QWidget* w) { return w != popup; });
    windows.insert(windows.end(), popups.begin(), popups.end());
    windows.insert(windows.end(), tips.begin(), tips.end());
    return windows;
}

QWidget* FrameMirror::WindowAt(const QPoint& global) const {
    // An open popup has the mouse (as with a pointer grab); Qt closes it on a click outside.
    if (QWidget* popup = QApplication::activePopupWidget()) {
        return popup;
    }
    const auto stack = Stack();
    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        if ((*it)->windowType() != Qt::ToolTip && (*it)->geometry().contains(global)) {
            return *it;
        }
    }
    return main;
}

QRect FrameMirror::TitleStrip(const QWidget* w) const {
    if (!w || w == main || !w->isWindow() || !IsDialogLike(w) || IsRenderWindow(w)) {
        return {};
    }
    const QRect r = w->geometry();
    return QRect(r.left() - 1, r.top() - kTitleHeight, r.width() + 2, kTitleHeight);
}

QRect FrameMirror::CloseBox(const QWidget* w) const {
    const QRect strip = TitleStrip(w);
    if (strip.isEmpty()) {
        return {};
    }
    // The window's own flags: a window that asked for no close button gets none here either.
    const Qt::WindowFlags flags = w->windowFlags();
    if ((flags & Qt::CustomizeWindowHint) && !(flags & Qt::WindowCloseButtonHint)) {
        return {};
    }
    return QRect(strip.right() + 1 - kCloseWidth, strip.top(), kCloseWidth, strip.height());
}

QWidget* FrameMirror::StripAt(const QPoint& global) const {
    const auto stack = Stack();
    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        QWidget* w = *it;
        if (w->windowType() == Qt::ToolTip) {
            continue;
        }
        if (w->geometry().contains(global)) {
            return nullptr; // a window above is there
        }
        if (TitleStrip(w).contains(global)) {
            return w;
        }
    }
    return nullptr;
}

bool FrameMirror::TitleStripClick(const FrameXr::HomePanelEvent& e, const QPointF& global) {
    using Type = FrameXr::HomePanelEvent::Type;
    const QPoint at = global.toPoint();
    if (e.type == Type::Press) {
        QWidget* w = StripAt(at);
        if (!w) {
            return false;
        }
        strip_held = true;
        strip_press = nullptr;
        // A modal dialog over the window: its close button does nothing, as on the desktop.
        QWidget* modal = QApplication::activeModalWidget();
        if (CloseBox(w).contains(at) && (!modal || modal == w)) {
            strip_press = w;
        }
        LOG_INFO(Frontend, "xr: home panel: press on the title strip of {}{}",
                 w->metaObject()->className(), strip_press ? " (close button)" : "");
        return true;
    }
    if (e.type == Type::Release && strip_held) {
        strip_held = false;
        const QPointer<QWidget> w = strip_press;
        strip_press = nullptr;
        if (w && w->isVisible() && CloseBox(w).contains(at)) {
            LOG_INFO(Frontend, "xr: home panel: close button closes {}", w->metaObject()->className());
            w->close();
        }
        return true;
    }
    return false;
}

void FrameMirror::CloseAfterEscape(QWidget* target) {
    if (!target || target == main || !target->isWindow() || target->windowType() == Qt::Popup ||
        qobject_cast<QDialog*>(target)) {
        return;
    }
    QPointer<QWidget> window{target};
    QTimer::singleShot(0, this, [this, window] {
        if (window && window != main && window->isVisible()) {
            LOG_INFO(Frontend, "xr: home panel: B closes {} (Escape left it open)",
                     window->metaObject()->className());
            window->close();
            MarkDirty();
        }
    });
}

bool FrameMirror::Transient(const QWidget* w) const {
    return FrameOffscreen::Transient(w, main); // AzaharFrame stall
}

bool FrameMirror::KeepOffscreen(QWidget* w) {
    return FrameOffscreen::Keep(w, main);
}

void FrameMirror::RefocusMain() {
    QPointer<QWidget> window = main;
    QTimer::singleShot(0, this, [window] {
        // Not while a popup or modal dialog still has the keyboard (activating the main window
        // would close the popup under it).
        if (window && !QApplication::activePopupWidget() && !QApplication::activeModalWidget()) {
            window->raise();
            window->activateWindow();
        }
    });
}

bool FrameMirror::FilterVr(QObject* object, QEvent* event) {
    switch (event->type()) {
    case QEvent::ToolTip:
        return true; // no tooltips in VR (they are windows, and cannot be hovered anyway)
    case QEvent::Polish:
    case QEvent::ShowToParent:
    case QEvent::WinIdChange:
        if (auto* w = qobject_cast<QWidget*>(object)) {
            KeepOffscreen(w);
        }
        return false;
    case QEvent::Show:
    case QEvent::Hide: {
        auto* w = qobject_cast<QWidget*>(object);
        if (!w || w == main || !w->isWindow() || w->windowType() == Qt::Desktop) {
            return false;
        }
        const bool shown = event->type() == QEvent::Show;
        LOG_INFO(Frontend, "xr: top-level {} {} in VR ({}, window type {})",
                 w->metaObject()->className(), shown ? "mapped" : "unmapped",
                 w->testAttribute(Qt::WA_DontShowOnScreen) ? "offscreen, not on the screen"
                                                           : "ON THE SCREEN",
                 static_cast<int>(w->windowType()));
        if (!shown) {
            RefocusMain();
        }
        return false;
    }
    default:
        return false;
    }
}

void FrameMirror::ReleaseOffscreen() {
    FrameOffscreen::Release(main, this); // AzaharFrame stall: closed before it may map
    if (main) {
        main->raise();
        main->activateWindow();
    }
}

bool FrameMirror::eventFilter(QObject* object, QEvent* event) {
    // AzaharFrame stall: a window kept off the screen that hid without the attribute (a message
    // box) leaves Qt's modal list here, in VR and in flat (frame_offscreen.h).
    if (event->type() == QEvent::Hide) {
        if (auto* w = qobject_cast<QWidget*>(object); w && w != main && w->isWindow()) {
            FrameOffscreen::DropStaleModal(w);
        }
    }
    // AzaharFrame popups: the windows' order on the panel, as a window manager keeps it: one
    // that shows or is raised goes on top (Qt's list of top-level windows is in creation order,
    // so a window opened after another was drawn under it and B went to the one below).
    if (event->type() == QEvent::Show || event->type() == QEvent::ZOrderChange) {
        if (auto* w = qobject_cast<QWidget*>(object);
            w && w != main && w->isWindow() && w->windowType() != Qt::Popup &&
            w->windowType() != Qt::ToolTip && w->windowType() != Qt::Desktop) {
            std::erase_if(raised, [w](const QPointer<QWidget>& p) { return !p || p == w; });
            raised.emplace_back(w);
        }
    }
    // AzaharFrame popups: in VR a popup stays on the panel (Qt keeps it on the screen, which is
    // larger than the window: a context menu low in the game list reached past the panel's edge,
    // where the beam cannot go).
    if (event->type() == QEvent::Show && vr_showing) {
        if (auto* w = qobject_cast<QWidget*>(object); w && w->windowType() == Qt::Popup) {
            FitPopup(w);
        }
    }
    // AzaharFrame popups: a menu or list kept off the screen is an open popup for Qt too, so it
    // takes the beam, closes on a click outside or Escape, and leaves the panel when it hides.
    if (event->type() == QEvent::ShowToParent) {
        if (auto* w = qobject_cast<QWidget*>(object); w && w->isWindow()) {
            FrameOffscreen::OpenPopup(w);
        }
    }
    if (vr_showing && FilterVr(object, event)) {
        return true;
    }
    // AzaharFrame flatdialog: in Flat a window Azahar opens becomes the theater screen's picture
    // (gamescope shows the newest window): sized 16:9 inside the main window's size before it
    // maps, and again once its own showEvent has run (frame_flat_dialog.h).
    if (event->type() == QEvent::Show && !vr_showing) {
        if (auto* w = qobject_cast<QWidget*>(object);
            w && w != main && w->isWindow() && IsDialogLike(w) && !IsRenderWindow(w) &&
            !w->testAttribute(Qt::WA_DontShowOnScreen)) {
            FrameFlatDialog::Fit(w, main, true);
            QPointer<QWidget> window{w};
            QTimer::singleShot(0, this, [this, window] {
                if (window && window->isVisible() && !vr_showing) {
                    FrameFlatDialog::Fit(window, main, false);
                }
            });
        }
    }
    // AzaharFrame tabmenu: a dialog over the paused game (a warning, an error, a file dialog) is
    // seen in Azahar's window, so the in-game menu shows the window.
    if (event->type() == QEvent::Show && vr_showing && game_running && menu_open && !menu_window) {
        if (auto* w = qobject_cast<QWidget*>(object);
            w && w != main && w->isWindow() && IsDialogLike(w) && !IsRenderWindow(w)) {
            LOG_INFO(Frontend, "xr: in-game menu: {} opened, showing Azahar's window",
                     w->metaObject()->className());
            SetMenuWindow(true);
        }
    }
    if (!Capturing() || capturing) {
        return false;
    }
    switch (event->type()) {
    case QEvent::UpdateRequest:
    case QEvent::Paint:
    case QEvent::Hide:
    case QEvent::Move:
    case QEvent::Resize:
    case QEvent::WindowStateChange:
        MarkDirty();
        break;
    case QEvent::Show:
        MarkDirty();
        if (auto* w = qobject_cast<QWidget*>(object);
            w && w != main && w->isWindow() && IsDialogLike(w) && !IsRenderWindow(w)) {
            QPointer<QWidget> dialog{w};
            QTimer::singleShot(0, this, [this, dialog] {
                if (dialog) {
                    FitDialog(dialog);
                }
            });
        }
        break;
    default:
        break;
    }
    return false;
}

void FrameMirror::FitPopup(QWidget* popup) {
    if (!main) {
        return;
    }
    const QRect area = Canvas();
    QRect r = popup->geometry();
    if (area.isEmpty() || area.contains(r)) {
        return;
    }
    // Moved, not resized, as Qt keeps a menu on its screen: one too low opens upwards from where
    // it would have opened (a context menu then ends at the beam, not under it), else it is moved
    // up or left by what is past the edge.
    if (r.bottom() > area.bottom()) {
        if (r.top() - r.height() >= area.top()) {
            r.moveBottom(r.top() - 1);
        } else {
            r.moveBottom(area.bottom());
        }
    }
    if (r.right() > area.right()) {
        r.moveRight(area.right());
    }
    if (r.top() < area.top()) {
        r.moveTop(area.top());
    }
    if (r.left() < area.left()) {
        r.moveLeft(area.left());
    }
    if (r != popup->geometry()) {
        LOG_INFO(Frontend, "xr: home panel: {} moved onto the panel ({},{} to {},{})",
                 popup->metaObject()->className(), popup->x() - area.x(), popup->y() - area.y(),
                 r.x() - area.x(), r.y() - area.y());
        popup->move(r.topLeft() + (popup->pos() - popup->geometry().topLeft()));
    }
}

void FrameMirror::FitDialog(QWidget* dialog) {
    if (!main || !dialog->isVisible()) {
        return;
    }
    // Centred over the main window and, where its minimum size allows, no larger than it
    // (title strip included). A larger one grows the panel (Canvas).
    const QRect area = main->geometry();
    const QSize room(area.width() - 16, area.height() - kTitleHeight - 16);
    const QSize size = dialog->size().boundedTo(room).expandedTo(dialog->minimumSize());
    if (size != dialog->size()) {
        dialog->resize(size);
    }
    const QPoint pos(area.left() + (area.width() - size.width()) / 2,
                     area.top() + (area.height() - size.height() + kTitleHeight) / 2);
    if (dialog->geometry().topLeft() != pos) {
        dialog->move(pos + (dialog->pos() - dialog->geometry().topLeft())); // frame offset
    }
    MarkDirty();
}

void FrameMirror::MarkDirty() {
    if (!Capturing() || capturing) {
        return;
    }
    dirty = true;
    if (!capture_timer.isActive()) {
        // At most 30 a second, and the GUI thread keeps at least half of its time.
        const qint64 gap = std::max(kCaptureMs, 2 * last_cost_ms);
        capture_timer.start(static_cast<int>(std::max<qint64>(0, gap - since_capture.elapsed())));
    }
}

namespace {
// What is behind the windows on the panel. PSXR: PCSX2's themes set the palette (Azahar's dark
// themes are style sheets with a light palette, which needed their own colours here).
QColor PanelBackground(const QWidget* main) {
    return main->palette().color(QPalette::Window);
}
} // namespace

void FrameMirror::Capture() {
    if (!main || !Capturing() || capturing) {
        return;
    }
    if (ApplyWindowSize()) {
        MarkDirty(); // the layout settles first; the Resize event would do it too
        return;
    }
    FitGameList();
    dirty = false;
    since_capture.restart();
    QElapsedTimer cost;
    cost.start();
    const auto account = [&] {
        last_cost_ms = static_cast<int>(cost.elapsed());
        total_cost_ms += last_cost_ms;
    };
    const QRect canvas = Canvas();
    if (canvas.isEmpty()) {
        return;
    }
    const float panel_scale = PanelScale(canvas.size());
    const qreal s = Scale(canvas.size(), panel_scale);
    const QSize px(qRound(canvas.width() * s), qRound(canvas.height() * s));
    QImage img(px, QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(s);
    img.fill(PanelBackground(main));
    capturing = true;
    {
        QPainter p(&img);
        main->render(&p, main->geometry().topLeft() - canvas.topLeft(), QRegion(),
                     QWidget::DrawWindowBackground | QWidget::DrawChildren);
        bool dimmed = false;
        QWidget* const modal = QApplication::activeModalWidget();
        for (QWidget* w : Stack()) {
            const QRect r = w->geometry().translated(-canvas.topLeft());
            const bool dialog = w->windowType() != Qt::Popup && w->windowType() != Qt::ToolTip;
            if (dialog) {
                // The main window behind a modal dialog is dimmed, as it cannot be used.
                if (!dimmed && (w == modal || w->isModal())) {
                    p.fillRect(QRect(QPoint(), canvas.size()), QColor(0, 0, 0, 110));
                    dimmed = true;
                }
                const QRect title(r.left() - 1, r.top() - kTitleHeight, r.width() + 2, kTitleHeight);
                p.fillRect(title, w->palette().color(QPalette::Highlight).darker(130));
                // AzaharFrame popups: the close button (the window manager's is not drawn).
                const QRect close = CloseBox(w).translated(-canvas.topLeft());
                if (!close.isEmpty()) {
                    p.fillRect(close.adjusted(4, 4, -4, -4), QColor(255, 255, 255, 46));
                    const QPoint c = close.center();
                    const int k = kTitleHeight / 5;
                    p.setPen(QPen(Qt::white, 2.0, Qt::SolidLine, Qt::RoundCap));
                    p.setRenderHint(QPainter::Antialiasing, true);
                    p.drawLine(c + QPoint(-k, -k), c + QPoint(k, k));
                    p.drawLine(c + QPoint(-k, k), c + QPoint(k, -k));
                    p.setRenderHint(QPainter::Antialiasing, false);
                }
                QFont font = w->font();
                font.setBold(true);
                p.setFont(font);
                p.setPen(Qt::white);
                p.drawText(title.adjusted(10, 0, close.isEmpty() ? -10 : -kCloseWidth - 4, 0),
                           Qt::AlignVCenter | Qt::AlignLeft,
                           p.fontMetrics().elidedText(w->windowTitle(), Qt::ElideRight,
                                                      title.width() - 14 - (close.isEmpty() ? 0 : kCloseWidth)));
            }
            w->render(&p, r.topLeft(), QRegion(),
                      QWidget::DrawWindowBackground | QWidget::DrawChildren);
            if (dialog) {
                p.setPen(QColor(0, 0, 0, 170));
                p.setBrush(Qt::NoBrush);
                p.drawRect(r.adjusted(-1, -kTitleHeight, 0, 0));
            }
        }
    }
    capturing = false;
    captures++;
    if (log_layout) {
        LogLayout(canvas);
    }

    const QImage rgba = img.convertToFormat(QImage::Format_RGBA8888);
    const std::size_t bytes = static_cast<std::size_t>(px.width()) * px.height() * 4;
    if (rgba.bytesPerLine() != px.width() * 4) {
        account();
        return; // cannot happen for 4-byte pixels
    }
    const uchar* bits = rgba.constBits();
    if (last_image && last_image->width == static_cast<uint32_t>(px.width()) &&
        last_image->height == static_cast<uint32_t>(px.height()) &&
        last_image->panel_scale == panel_scale &&
        std::memcmp(last_image->rgba.data(), bits, bytes) == 0) {
        account();
        return; // unchanged
    }
    auto out = std::make_shared<FrameXr::HomePanelImage>();
    out->width = static_cast<uint32_t>(px.width());
    out->height = static_cast<uint32_t>(px.height());
    out->rgba.assign(bits, bits + bytes);
    out->panel_scale = panel_scale;
    last_image = out;
    published++;
    FrameXr::SetHomePanelImage(std::move(out));
    account();
    if (!logged || logged_size != canvas.size()) {
        logged = true;
        logged_size = canvas.size();
        LOG_INFO(Frontend,
                 "xr: home panel: window {}x{} at {:.2f} pixels per pixel -> {}x{}, panel {:.2f} "
                 "times its width",
                 canvas.width(), canvas.height(), s, px.width(), px.height(), panel_scale);
    }
}

void FrameMirror::Queue(const FrameXr::HomePanelEvent& e) {
    std::scoped_lock lock{queue_mutex};
    if (e.type == FrameXr::HomePanelEvent::Type::Move && !queue.empty() &&
        queue.back().type == FrameXr::HomePanelEvent::Type::Move) {
        queue.back() = e; // only the newest hover position matters
    } else {
        queue.push_back(e);
    }
    if (!drain_queued) {
        drain_queued = true;
        QMetaObject::invokeMethod(this, [this] { Drain(); }, Qt::QueuedConnection);
    }
}

void FrameMirror::Drain() {
    // One event at a time: Deliver can run a nested event loop (a context menu's QMenu::exec,
    // a dialog's exec) until a later event ends it, so the events after it are handed to another
    // Drain, which that loop runs. (A right click's release, queued with its press, waited for the
    // menu to close before: the menu saw the right button held the whole time.)
    for (;;) {
        FrameXr::HomePanelEvent e;
        {
            std::scoped_lock lock{queue_mutex};
            if (queue.empty()) {
                drain_queued = false;
                return;
            }
            e = queue.front();
            queue.erase(queue.begin());
            drain_queued = !queue.empty();
            if (drain_queued) {
                QMetaObject::invokeMethod(this, [this] { Drain(); }, Qt::QueuedConnection);
            }
        }
        Deliver(e);
    }
}

void FrameMirror::Back() {
    FrameXr::HomePanelEvent e;
    e.type = FrameXr::HomePanelEvent::Type::Escape;
    Deliver(e);
}

void FrameMirror::Deliver(const FrameXr::HomePanelEvent& e) {
    using Type = FrameXr::HomePanelEvent::Type;
    if (!main) {
        return;
    }
    if (e.type == Type::Leave) {
        // AzaharFrame popups: the beam left the panel (the hover goes, as for a mouse).
        FrameOffscreen::PointerIn(pointer_in, nullptr, {}, {});
        MarkDirty();
        return;
    }
    if (e.type == Type::ListStep || e.type == Type::ListStart) {
        ListInput(e); // AzaharFrame gamelist
        return;
    }
    if (e.type == Type::Escape) {
        // In the in-game menu, B with no menu or dialog open closes it (and resumes the game).
        if (menu_open && close_menu && !QApplication::activePopupWidget() &&
            !QApplication::activeModalWidget()) {
            const auto stack = Stack();
            if (std::none_of(stack.begin(), stack.end(), [](QWidget* w) { return IsDialogLike(w); })) {
                if (vr_showing && menu_window) {
                    // AzaharFrame tabmenu: from Azahar's window back to the tab menu.
                    LOG_INFO(Frontend, "xr: in-game menu: B goes back to the tab menu");
                    SetMenuWindow(false);
                    return;
                }
                LOG_INFO(Frontend, "xr: {}: B closes it",
                         vr_showing ? "in-game menu" : "Flat menu");
                close_menu();
                return;
            }
        }
        QWidget* target = QApplication::activePopupWidget();
        if (!target) {
            target = QApplication::activeModalWidget();
        }
        if (!target) {
            const auto stack = Stack();
            for (auto it = stack.rbegin(); it != stack.rend() && !target; ++it) {
                if (IsDialogLike(*it)) {
                    target = *it;
                }
            }
        }
        if (!target) {
            target = main;
        }
        if (QWindow* win = target->windowHandle()) {
            LOG_INFO(Frontend, "xr: home panel: Escape to {}",
                     target->metaObject()->className());
            const QPointer<QWidget> window{target};
            const QString esc(QChar(0x1b));
            {
                // AzaharFrame popups: Exit Fullscreen's Esc must not take it (frame_offscreen.h).
                std::optional<FrameOffscreen::EscapeShortcutsPaused> paused;
                if (target != main) {
                    paused.emplace(main);
                }
                qt_handleKeyEvent(win, QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier, esc,
                                  false, 1);
                qt_handleKeyEvent(win, QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier, esc,
                                  false, 1);
            }
            if (window) {
                CloseAfterEscape(window); // AzaharFrame popups
            }
        }
        MarkDirty();
        return;
    }

    const QRect canvas = Canvas();
    const QPointF global(canvas.x() + e.u * canvas.width(), canvas.y() + e.v * canvas.height());
    // AzaharFrame popups: a left click on a window's title strip (its close button) is the
    // mirror's own; no popup is open then (a click outside a popup is the popup's).
    if ((e.type == Type::Press || e.type == Type::Release) &&
        e.button == FrameXr::HomePanelEvent::Button::Left && !QApplication::activePopupWidget() &&
        !(e.type == Type::Press && grab) && TitleStripClick(e, global)) {
        MarkDirty();
        return;
    }
    QWidget* target = QApplication::activePopupWidget();
    if (!target) {
        target = grab ? grab.data() : WindowAt(global.toPoint());
    }
    QWindow* win = target ? target->windowHandle() : nullptr;
    if (!win) {
        return;
    }
    // The widget's geometry, not the QWindow's: a window kept off the screen (vrfocus) never
    // has its QWindow moved.
    const QPointF local = global - QPointF(target->geometry().topLeft());
    const Qt::MouseButton button =
        e.button == FrameXr::HomePanelEvent::Button::Right ? Qt::RightButton : Qt::LeftButton;
    FrameOffscreen::PointerIn(pointer_in, win, local, global); // AzaharFrame popups
    const auto move = [&] {
        if (global != last_global) {
            qt_handleMouseEvent(win, local, global, buttons, Qt::NoButton, QEvent::MouseMove,
                                Qt::NoModifier, Timestamp());
            last_global = global;
        }
    };
    switch (e.type) {
    case Type::Move:
        move();
        break;
    case Type::Press:
        move();
        buttons |= button;
        grab = target;
        // AzaharFrame popups: a click in a window behind another brings it to the front.
        if (target != main && IsDialogLike(target) && !raised.empty() && raised.back() != target) {
            target->raise();
            MarkDirty();
        }
        LOG_INFO(Frontend, "xr: home panel: {} press at {:.0f},{:.0f} in {}",
                 button == Qt::RightButton ? "right" : "left", global.x() - canvas.x(),
                 global.y() - canvas.y(), target->metaObject()->className());
        qt_handleMouseEvent(win, local, global, buttons, button, QEvent::MouseButtonPress,
                            Qt::NoModifier, Timestamp());
        break;
    case Type::Release:
        move();
        buttons &= ~button;
        if (!buttons) {
            grab = nullptr;
        }
        qt_handleMouseEvent(win, local, global, buttons, button, QEvent::MouseButtonRelease,
                            Qt::NoModifier, Timestamp());
        if (button == Qt::LeftButton) { // AzaharFrame keyboard: a click into a text field
            QTimer::singleShot(0, this, [this] { CheckTextFocus(true); });
        }
        break;
    case Type::Wheel:
        move();
        qt_handleWheelEvent(win, local, global, QPoint(), QPoint(0, qRound(e.wheel * 120.0f)),
                            Qt::NoModifier, Qt::NoScrollPhase);
        break;
    default:
        break;
    }
    // A hover that changes something repaints (and so is captured); a plain move must not
    // cost a capture.
    if (e.type != Type::Move) {
        MarkDirty();
    }
}

// AzaharFrame gamelist ---------------------------------------------------------------------

QAbstractItemView* FrameMirror::GameListTree() const {
    if (!main) {
        return nullptr;
    }
    // PSXR: PCSX2's list (a table) or grid (covers), the one shown.
    QWidget* list = GameListWidgetOf(main);
    if (!list) {
        return nullptr;
    }
    QAbstractItemView* any = nullptr;
    for (QAbstractItemView* view : list->findChildren<QAbstractItemView*>()) {
        if (!qobject_cast<QTableView*>(view) && !qobject_cast<QListView*>(view)) {
            continue;
        }
        if (view->isVisible()) {
            return view;
        }
        any = any ? any : view;
    }
    return any;
}

FrameXr::Input::ListNavState FrameMirror::ListState() const {
    FrameXr::Input::ListNavState s;
    s.game_running = game_running;
    s.vr_showing = vr_showing;
    const QAbstractItemView* tree = GameListTree();
    s.list_visible = tree && tree->isVisible();
    s.popup_open = QApplication::activePopupWidget() != nullptr;
    s.dialog_open = QApplication::activeModalWidget() != nullptr;
    for (const QWidget* w : QApplication::topLevelWidgets()) {
        if (w != main && w->isVisible() && IsDialogLike(w) && !IsRenderWindow(w)) {
            s.dialog_open = true;
        }
    }
    const QWidget* active = QApplication::activeWindow();
    s.main_active = main && active == main;
    s.none_active = active == nullptr;
    return s;
}

bool FrameMirror::ListTakesPad() const {
    return FrameXr::Input::ListNavAllowed(ListState());
}

void FrameMirror::UpdateListNav() {
    const FrameXr::Input::ListNavState s = ListState();
    const bool allowed = FrameXr::Input::ListNavAllowed(s);
    if (allowed != list_nav_sent || !list_nav_logged) {
        list_nav_sent = allowed;
        list_nav_logged = true;
        FrameXr::SetHomePanelListNav(allowed);
        LOG_INFO(Frontend,
                 "xr: game list: controller {} (game {}, list {}, popup {}, dialog {}, active "
                 "{}, {})",
                 allowed ? "on" : "off", s.game_running, s.list_visible, s.popup_open,
                 s.dialog_open, s.main_active ? "main" : s.none_active ? "none" : "other",
                 s.vr_showing ? "VR" : "flat");
    }
}

void FrameMirror::ListInput(const FrameXr::HomePanelEvent& e) {
    const bool start = e.type == FrameXr::HomePanelEvent::Type::ListStart;
    QAbstractItemView* tree = GameListTree();
    if (!tree || !FrameXr::Input::ListNavAllowed(ListState())) {
        LOG_INFO(Frontend, "xr: game list: {} ignored, the list does not take it now",
                 start ? "double tap of A" : "step");
        UpdateListNav();
        return;
    }
    if (start && list_game_chosen.isValid() && list_game_chosen.elapsed() < 1000) {
        LOG_INFO(Frontend, "xr: game list: double tap of A was the beam's double click on a game");
        return;
    }
    if (!tree->hasFocus()) {
        tree->setFocus(Qt::OtherFocusReason);
    }
    // PSXR: a row's name from PCSX2's Title column (the table's cells are its columns, the
    // grid shows the Cover column of the same model).
    const auto title = [](const QModelIndex& index) {
        return index.siblingAtColumn(kTitleColumn).data().toString().simplified();
    };
    auto* grid = qobject_cast<QListView*>(tree);
    const int column = grid ? grid->modelColumn() : kTitleColumn;
    // PSXR: PCSX2 starts the selected game, and its list can have a current row that is not
    // selected (nothing highlighted): that is Azahar's nothing highlighted yet too.
    const QModelIndex current = tree->currentIndex();
    const bool highlighted =
        current.isValid() && tree->selectionModel() &&
        tree->selectionModel()->isRowSelected(current.row(), current.parent());
    if (!highlighted) {
        // Nothing highlighted yet: the first game (PSXR: the current row if there is one).
        // PSXR: PCSX2's list is flat (Azahar's tree has folders).
        const QAbstractItemModel* model = tree->model();
        if (model && model->rowCount() > 0) {
            const QModelIndex first = model->index(current.isValid() ? current.row() : 0, column);
            tree->setCurrentIndex(first);
            tree->selectionModel()->select(
                first, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
            tree->scrollTo(first);
        }
        LOG_INFO(Frontend, "xr: game list: highlight on \"{}\"",
                 title(tree->currentIndex()).toStdString());
        MarkDirty();
        return;
    }
    if (grid && !start) {
        // PSXR: in PCSX2's grid of covers a step is the game before or after (Up and Down there
        // move by a row of covers).
        const QAbstractItemModel* model = tree->model();
        const int row = std::clamp(current.row() + e.step, 0, model->rowCount() - 1);
        const QModelIndex next = model->index(row, column);
        tree->setCurrentIndex(next);
        tree->selectionModel()->select(
            next, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        tree->scrollTo(next);
        LOG_INFO(Frontend, "xr: game list: {} to \"{}\"", e.step < 0 ? "up" : "down",
                 title(next).toStdString());
        MarkDirty();
        return;
    }
    const int key = start ? Qt::Key_Return : e.step < 0 ? Qt::Key_Up : Qt::Key_Down;
    const QString text = start ? QStringLiteral("\r") : QString();
    const QString before = title(tree->currentIndex());
    for (int i = 0; i < (start ? 1 : std::max(1, std::abs(e.step))); i++) {
        QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier, text);
        QCoreApplication::sendEvent(tree, &press);
        QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier, text);
        QCoreApplication::sendEvent(tree, &release);
    }
    if (start) {
        LOG_INFO(Frontend, "xr: game list: double tap of A starts \"{}\"", before.toStdString());
    } else {
        LOG_INFO(Frontend, "xr: game list: {} to \"{}\"", e.step < 0 ? "up" : "down",
                 title(tree->currentIndex()).toStdString());
    }
    MarkDirty();
}

void FrameMirror::ApplyDragDistance() {
    if (qt_drag_distance < 0) {
        return;
    }
    int distance = qt_drag_distance;
    if (vr_showing && main) {
        distance = std::max(distance, static_cast<int>(std::lround(main->width() * kDragFraction)));
    }
    if (QGuiApplication::styleHints()->startDragDistance() != distance) {
        QGuiApplication::styleHints()->setStartDragDistance(distance);
        LOG_INFO(Frontend, "xr: start-drag distance {} pixels", distance);
    }
}

// Test aid (AZAHARFRAME_MIRROR_LOG_LAYOUT=1): where the menu entries, game list rows and
// dialog buttons are on the panel (window pixels, and u,v), logged when they change,
// so scripted controller input (tools/xrmock) can aim at them.
void FrameMirror::LogLayout(const QRect& canvas) {
    std::vector<std::string> lines;
    const auto add = [&](const char* kind, const QString& text, const QRect& global_rect,
                         bool enabled) {
        const QRect r = global_rect.translated(-canvas.topLeft());
        const QPoint c = r.center();
        lines.push_back(fmt::format("xr layout: {} \"{}\"{} at {},{} {}x{} centre {},{} (u {:.4f} v {:.4f})",
                                    kind, text.toStdString(), enabled ? "" : " (disabled)",
                                    r.x(), r.y(), r.width(), r.height(), c.x(), c.y(),
                                    (c.x() + 0.5) / canvas.width(),
                                    (c.y() + 0.5) / canvas.height()));
    };
    if (auto* bar = main->findChild<QMenuBar*>(); bar && bar->isVisible()) {
        for (QAction* a : bar->actions()) {
            const QRect g = bar->actionGeometry(a);
            if (!g.isEmpty()) {
                add("menubar", a->text(), QRect(bar->mapToGlobal(g.topLeft()), g.size()),
                    a->isEnabled());
            }
        }
    }
    // PSXR: PCSX2's list, its rows by their Title cell (Azahar's tree had folders).
    if (QAbstractItemView* tree = GameListTree(); tree && tree->isVisible() && tree->model()) {
        const auto* model = tree->model();
        auto* grid = qobject_cast<QListView*>(tree);
        const int column = grid ? grid->modelColumn() : kTitleColumn;
        for (int r = 0; r < model->rowCount(); r++) {
            const QModelIndex index = model->index(r, column);
            const QRect v = tree->visualRect(index);
            if (!v.isEmpty()) {
                add("game list", index.siblingAtColumn(kTitleColumn).data().toString().simplified(),
                    QRect(tree->viewport()->mapToGlobal(v.topLeft()), v.size()), true);
            }
        }
    }
    // AzaharFrame popups: the status bar's labels (the Multiplayer room link) and the title
    // strips' close buttons.
    if (auto* status = main->findChild<QStatusBar*>(); status && status->isVisible()) {
        for (QLabel* l : status->findChildren<QLabel*>()) {
            if (l->isVisible() && !l->text().isEmpty() && l->window() == main) {
                add("status", l->text(), QRect(l->mapToGlobal(QPoint()), l->size()), l->isEnabled());
            }
        }
    }
    for (QWidget* w : Stack()) {
        if (const QRect close = CloseBox(w); !close.isEmpty()) {
            add("close button", w->windowTitle(), close, true);
        }
        if (auto* menu = qobject_cast<QMenu*>(w)) {
            for (QAction* a : menu->actions()) {
                const QRect g = menu->actionGeometry(a);
                if (!g.isEmpty() && !a->isSeparator()) {
                    add("menu item", a->text(), QRect(menu->mapToGlobal(g.topLeft()), g.size()),
                        a->isEnabled());
                }
            }
        } else if (IsDialogLike(w)) {
            add("dialog", w->windowTitle(), w->geometry(), true);
            for (QAbstractButton* b : w->findChildren<QAbstractButton*>()) {
                if (b->isVisible() && !b->text().isEmpty()) {
                    add("button", b->text(), QRect(b->mapToGlobal(QPoint()), b->size()),
                        b->isEnabled());
                }
            }
            // PSXR next-files: its text fields by their object names (a file dialog's name field)
            for (QLineEdit* e : w->findChildren<QLineEdit*>()) {
                if (e->isVisible() && !e->objectName().isEmpty()) {
                    add("field", e->objectName(), QRect(e->mapToGlobal(QPoint()), e->size()),
                        e->isEnabled());
                }
            }
        }
    }
    std::string all;
    for (const auto& l : lines) {
        all += l;
        all += '\n';
    }
    if (all == last_layout) {
        return;
    }
    last_layout = all;
    LOG_INFO(Frontend, "xr layout: canvas {}x{} at {},{}", canvas.width(), canvas.height(),
             canvas.x(), canvas.y());
    for (const auto& l : lines) {
        LOG_INFO(Frontend, "{}", l);
    }
}

// ---- AzaharFrame keyboard: the headset keyboard (frame_xr/keyboard) ----------------------------

namespace {

// A widget that takes typed text: an editable line, spin box, combo box or text box.
bool IsTextField(const QWidget* w) {
    if (!w || !w->isVisible() || !w->isEnabled()) {
        return false;
    }
    if (const auto* line = qobject_cast<const QLineEdit*>(w)) {
        return !line->isReadOnly();
    }
    if (const auto* spin = qobject_cast<const QAbstractSpinBox*>(w)) {
        return !spin->isReadOnly();
    }
    if (const auto* combo = qobject_cast<const QComboBox*>(w)) {
        return combo->isEditable();
    }
    if (const auto* text = qobject_cast<const QTextEdit*>(w)) {
        return !text->isReadOnly();
    }
    if (const auto* plain = qobject_cast<const QPlainTextEdit*>(w)) {
        return !plain->isReadOnly();
    }
    return false;
}

int QtKey(const FrameXr::KeyboardEvent& e) {
    using Key = FrameXr::KeyboardEvent::Key;
    switch (e.key) {
    case Key::Character: {
        // Qt names a letter key by its capital; the rest of ASCII is its own key code.
        const int c = static_cast<int>(e.character);
        return c >= 'a' && c <= 'z' ? Qt::Key_A + (c - 'a') : c;
    }
    case Key::Backspace:
        return Qt::Key_Backspace;
    case Key::Tab:
        return (e.modifiers & FrameXr::KeyboardEvent::kShift) ? Qt::Key_Backtab : Qt::Key_Tab;
    case Key::Enter:
        return Qt::Key_Return;
    case Key::Escape:
        return Qt::Key_Escape;
    case Key::Insert:
        return Qt::Key_Insert;
    case Key::Delete:
        return Qt::Key_Delete;
    case Key::Home:
        return Qt::Key_Home;
    case Key::End:
        return Qt::Key_End;
    case Key::PageUp:
        return Qt::Key_PageUp;
    case Key::PageDown:
        return Qt::Key_PageDown;
    case Key::Left:
        return Qt::Key_Left;
    case Key::Up:
        return Qt::Key_Up;
    case Key::Right:
        return Qt::Key_Right;
    case Key::Down:
        return Qt::Key_Down;
    default:
        break;
    }
    return Qt::Key_F1 + (static_cast<int>(e.key) - static_cast<int>(Key::F1));
}

Qt::KeyboardModifiers QtModifiers(uint8_t bits) {
    Qt::KeyboardModifiers mods = Qt::NoModifier;
    if (bits & FrameXr::KeyboardEvent::kShift) {
        mods |= Qt::ShiftModifier;
    }
    if (bits & FrameXr::KeyboardEvent::kCtrl) {
        mods |= Qt::ControlModifier;
    }
    if (bits & FrameXr::KeyboardEvent::kAlt) {
        mods |= Qt::AltModifier;
    }
    if (bits & FrameXr::KeyboardEvent::kMeta) {
        mods |= Qt::MetaModifier;
    }
    return mods;
}

} // namespace

void FrameMirror::StartKeyboard() {
    FrameXr::SetKeyboardHandler([inbox = inbox](const FrameXr::KeyboardEvent& e) {
        std::scoped_lock lock{inbox->mutex};
        if (FrameMirror* owner = inbox->owner) {
            QMetaObject::invokeMethod(owner, [owner, e] { owner->TypeKey(e); }, Qt::QueuedConnection);
        }
    });
    focus_timer.setInterval(250);
    connect(&focus_timer, &QTimer::timeout, this, [this] { CheckTextFocus(false); });
    focus_timer.start();
}

QWidget* FrameMirror::KeyTarget() const {
    if (QWidget* popup = QApplication::activePopupWidget()) {
        return popup;
    }
    if (QWidget* modal = QApplication::activeModalWidget()) {
        return modal;
    }
    const auto stack = Stack();
    for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
        if (IsDialogLike(*it)) {
            return *it;
        }
    }
    return main;
}

void FrameMirror::TypeKey(const FrameXr::KeyboardEvent& e) {
    if (!main || !Capturing()) {
        return;
    }
    QWidget* target = KeyTarget();
    QWindow* win = target ? target->windowHandle() : nullptr;
    if (!win) {
        return;
    }
    // A real key press and release, so the focused widget types, edits or runs its shortcut.
    const int key = QtKey(e);
    const Qt::KeyboardModifiers mods = QtModifiers(e.modifiers);
    const QString text = QString::fromStdString(e.text);
    {
        std::optional<FrameOffscreen::EscapeShortcutsPaused> paused; // AzaharFrame popups
        if (key == Qt::Key_Escape && target != main) {
            paused.emplace(main);
        }
        qt_handleKeyEvent(win, QEvent::KeyPress, key, mods, text, false, 1);
        qt_handleKeyEvent(win, QEvent::KeyRelease, key, mods, text, false, 1);
    }
    MarkDirty();
    // Tab or Enter can move the keys to another widget, or close the dialog.
    QTimer::singleShot(0, this, [this] { CheckTextFocus(false); });
}

void FrameMirror::CheckTextFocus(bool clicked) {
    QWidget* target = Capturing() ? KeyTarget() : nullptr;
    QWidget* focus = target ? target->focusWidget() : nullptr;
    // PSXR next-files: a completer's list over a field (the file dialog's name as it is typed)
    // keeps the keys in the field: the list sends them on (QCompleter's popup has the field as its
    // focus proxy).
    if (!IsTextField(focus) && target && target == QApplication::activePopupWidget() &&
        IsTextField(target->focusProxy())) {
        focus = target->focusProxy();
    }
    const bool text = IsTextField(focus);
    if (text && clicked) {
        // Only a click on the field itself: one elsewhere that leaves the keys in it does not.
        // AzaharFrame qtfiles: or a click that just opened a list's name editor (the file
        // dialog's Rename and New Folder, from its menu).
        const auto* view =
            focus->parentWidget()
                ? qobject_cast<const QAbstractItemView*>(focus->parentWidget()->parentWidget())
                : nullptr;
        const bool item_editor = view && focus->parentWidget() == view->viewport();
        if (focus->rect().contains(focus->mapFromGlobal(last_global.toPoint())) ||
            (item_editor && !text_focus)) {
            FrameXr::OpenKeyboardForTextField();
        }
    } else if (!text && text_focus) {
        FrameXr::TextFieldFocusLost();
    }
    text_focus = text;
}
