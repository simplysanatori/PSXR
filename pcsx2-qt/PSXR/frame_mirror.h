// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.
// PSXR display: copied from Azahar VR src/citra_qt/frame_mirror.h (release/v1.6.0-rc3 c00087c07).
// PSXR's changes: PCSX2's game list (a table or a grid of covers in GameListWidget) for Azahar's
// tree, Window Scale from PSXR's store (VR/window_scale), PCSX2's game window (a
// QWindowContainer) for Azahar's GRenderWindow, PCSX2's console for the log. "PSXR:" marks them.

// AzaharFrame: Azahar's own Qt window as the VR home panel. While no game runs, the
// main window (with its open menus, popups, tooltips and dialogs composited where
// they are on the desktop) is rendered into an image whenever it repaints (at most
// 30 times a second) and handed to frame_xr, which shows it on a panel; the
// controller ray's hover, clicks, wheel and Escape come back and are fed to Qt as
// if they were the mouse and keyboard (the way QTest does), so menus, double
// clicks, context menus and dialogs behave as on the desktop.
//
// Set AZAHARFRAME_VR_PICKER=1 for the old VR game picker instead.
// Window Scale (Settings::values.vr_window_scale, 100 to 200 %) makes the window look larger on
// the panel by showing less of it: the window gets 1/scale of the logical size and the panel
// grows a little (kPanelGrowth); the image is rendered at more pixels per logical pixel, so
// the text stays sharp. Flat mode keeps the 100 % height at 16:9, the shape of SteamVR's theater
// screen (1252x704).
// AZAHARFRAME_MIRROR_SIZE=WxH sets the window size at 100 % (logical pixels, default
// 1056x704) and AZAHARFRAME_MIRROR_SCALE the image's pixels per window pixel (default: the
// image is about 2900 to 3400 pixels wide; it stays at most 3400 pixels wide or high).

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <mutex>
#include <vector>

#include <QElapsedTimer>
#include <QPointF> // PSXR: not pulled in by the Frame sysroot's Qt 6.10
#include <QRect>
#include <QSize>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include "vr/keyboard/keyboard.h"     // AzaharFrame keyboard
#include "vr/pointer/list_nav.h"      // AzaharFrame gamelist
#include "vr/qt_mirror/frame_xr_shim.h" // PSXR: Azahar's frame_xr.h

class QAbstractItemView;
class QPushButton;
class QToolBar;
class QWidget;
class QWindow;
struct FrameMirrorInbox;

class FrameMirror final : public QObject {
public:
    /// False when AZAHARFRAME_VR_PICKER=1 asks for the picker.
    static bool Wanted();

    /// Mirrors `main_window` as the home panel (GUI thread, after FrameXr::Start).
    explicit FrameMirror(QWidget* main_window);
    ~FrameMirror() override;

    /// A game started (no capture while it runs) or stopped (capture again). GUI thread.
    void SetGameRunning(bool running);
    /// The in-game menu opened (the window is captured over the paused game) or closed.
    void SetMenuOpen(bool open);
    bool MenuOpen() const {
        return menu_open;
    }
    /// AzaharFrame tabmenu: in VR the in-game menu is the tab menu (frame_xr/menu_panel.h) unless
    /// this window is asked for (Azahar's Window, More Settings) or a dialog opens over the game;
    /// B with nothing open goes back to the tab menu. Each menu opens on the tab menu.
    void SetMenuWindow(bool window);
    bool MenuWindow() const {
        return menu_window;
    }
    /// VR (a session: capture as above) or flat (the window is on the screen itself: no capture).
    void SetVrShowing(bool showing);
    /// The window back to the size for the mode, even when that size was asked for before (a
    /// fullscreen window that went back to normal: its old geometry is not this mode's).
    void RefitWindow();
    /// AzaharFrame vrqol: a button in the row at the top of the window that shows only while the
    /// in-game menu is open in VR (never on the desktop or in flat). New buttons go to the right
    /// of the ones before. `callback` runs on the GUI thread when the button is clicked (a
    /// checkable button is already toggled). Null when the window has no room for the row. The
    /// stock buttons (Quick Save, Quick Load, Passthrough) are added by citra_qt.cpp; the controls
    /// help and the stats panel add theirs here.
    QPushButton* AddVrMenuButton(const QString& label, std::function<void()> callback);
    /// What B does in the in-game menu when no menu or dialog is open: close it.
    void SetCloseMenuHandler(std::function<void()> handler) {
        close_menu = std::move(handler);
    }
    /// AzaharFrame flat4: B in the Flat menu, as in VR's: Escape to the open menu or dialog, else
    /// the close handler. GUI thread.
    void Back();
    /// AzaharFrame qtfit: the game list takes the controller's steps now (ListNavAllowed).
    bool ListTakesPad() const;
    /// PSXR: PCSX2's game list or grid, the one shown (nullptr: none).
    QAbstractItemView* ListView() const { return GameListTree(); }

protected:
    bool eventFilter(QObject* object, QEvent* event) override;

private:
    void Queue(const FrameXr::HomePanelEvent& e); // XR thread
    void Drain();
    void Deliver(const FrameXr::HomePanelEvent& e);
    void MarkDirty();
    void Capture();
    void LogLayout(const QRect& canvas);
    void FitDialog(QWidget* dialog);
    /// AzaharFrame popups: a popup reaching past the panel is moved onto it (VR).
    void FitPopup(QWidget* popup);
    // AzaharFrame vrfocus: in VR no other top-level window may map on the gamescope screen (it
    // could take the keyboard focus and die, and gamescope asserts on a focus that is gone).
    // They are shown with Qt::WA_DontShowOnScreen: Qt keeps them visible, painted and delivering
    // events, only the X window is never mapped, and the mirror renders them like before.
    /// True when `w` is a top-level window that must stay off the screen in VR.
    bool Transient(const QWidget* w) const;
    /// Marks `w` (a hidden top-level window) as not to map; true when it was.
    bool KeepOffscreen(QWidget* w);
    /// VR filter: tooltips off, windows off the screen, log lines, focus back to the main window.
    bool FilterVr(QObject* object, QEvent* event);
    /// Back in flat: the windows that were kept off the screen show again.
    void ReleaseOffscreen();
    /// The main window takes the keyboard focus again (it stays mapped; gamescope needs a holder).
    void RefocusMain();
    /// The panel's area (global): the main window and any dialog over it.
    QRect Canvas() const;
    /// Around the main window: top-level windows here belong on the panel.
    QRect Near() const;
    qreal Scale(const QSize& canvas, float panel_scale) const;
    /// Window Scale as a factor (1 to 2), from the setting.
    qreal WindowScale() const;
    /// The window's logical size at a Window Scale (the panel's whole width at 100 %).
    QSize WindowSizeFor(qreal window_scale) const;
    /// How much wider than its placed width the panel is: the growth for the Window Scale, and
    /// more for a dialog that does not fit the window, up to a limit.
    float PanelScale(const QSize& canvas) const;
    /// The window's logical size in flat: 16:9 at the 100 % height.
    QSize FlatWindowSize() const;
    /// Resizes the window to the size for the Window Scale (VR) or FlatWindowSize (flat).
    void FitGameList();
    /// True when the size changed.
    bool ApplyWindowSize();
    /// Visible top-level windows other than the main window, bottom to top.
    std::vector<QWidget*> Stack() const;
    QWidget* WindowAt(const QPoint& global) const;
    // AzaharFrame popups: the title strip the mirror draws over each window (there is no window
    // manager) has a close button, for windows whose own flags give them one.
    /// The title strip of `w` (global), or empty for a window drawn without one.
    QRect TitleStrip(const QWidget* w) const;
    /// The close button in TitleStrip(w), or empty when the window has none.
    QRect CloseBox(const QWidget* w) const;
    /// The window whose title strip is at `global` (topmost), or null.
    QWidget* StripAt(const QPoint& global) const;
    /// True when the left click at `global` was for a title strip (it does not reach Qt).
    bool TitleStripClick(const FrameXr::HomePanelEvent& e, const QPointF& global);
    /// B: Escape went to `target`; a window that is not a QDialog (which closes itself on
    /// Escape) and is still open on the next turn of the event loop is closed.
    void CloseAfterEscape(QWidget* target);
    std::vector<QPointer<QWidget>> raised; ///< windows, the one shown or raised last at the end
    QPointer<QWidget> strip_press; ///< the window whose close button the left button went down on
    bool strip_held = false;       ///< the left button went down on a title strip
    int Timestamp() const;

    QPointer<QWidget> main;
    QSize window_size{1056, 704}; // at 100 %; 3:2, the picker's shape
    qreal scale = 0.0;            // pixels per window pixel; 0: from the panel's size
    QSize requested_size;         ///< what ApplyWindowSize last asked the window for
    bool Capturing() const {
        return vr_showing && (!game_running || (menu_open && menu_window));
    }
    void Shown();

    void UpdateVrBar();
    QPointer<QToolBar> vr_bar; ///< AzaharFrame vrqol: hidden unless the in-game menu shows in VR

    bool game_running = false;
    bool menu_open = false;
    bool menu_window = false; ///< AzaharFrame tabmenu: the in-game menu shows this window
    bool vr_showing = true;
    std::function<void()> close_menu;
    bool capturing = false;
    bool panel_live = true; ///< AzaharFrame popups: Capturing() when Shown() last ran
    bool dirty = true;
    bool logged = false;
    QSize logged_size;
    bool log_layout = false;
    std::string last_layout;
    int captures = 0;
    int published = 0;
    int last_cost_ms = 0;
    qint64 total_cost_ms = 0;
    QTimer capture_timer; ///< single shot, at most every 33 ms
    QTimer refresh_timer; ///< a capture once a second, for repaints Qt does not report
    QElapsedTimer since_capture;
    QElapsedTimer clock;
    std::shared_ptr<const FrameXr::HomePanelImage> last_image;

    std::shared_ptr<FrameMirrorInbox> inbox;
    // Input from the XR thread, delivered on the GUI thread (moves coalesced).
    std::mutex queue_mutex;
    std::vector<FrameXr::HomePanelEvent> queue;
    bool drain_queued = false;
    Qt::MouseButtons buttons;
    QPointer<QWidget> grab; ///< the window a held button was pressed in
    QPointer<QWindow> pointer_in; ///< AzaharFrame popups: the window the beam last entered
    QPointF last_global{-1.0, -1.0};

    // AzaharFrame gamelist: the game list with the controller (frame_xr/input/list_nav.h). The
    // rule is checked every kListNavMs and sent to frame_xr, which sends ListStep and ListStart
    // only while it holds; ListInput checks it again and turns them into Up, Down and Return
    // for the list.
    QAbstractItemView* GameListTree() const; // PSXR: PCSX2's list or grid, the one shown
    FrameXr::Input::ListNavState ListState() const;
    void UpdateListNav();
    void ListInput(const FrameXr::HomePanelEvent& e);
    /// In VR, Qt's start-drag distance grows to kDragFraction of the window's width, so a
    /// shaking beam does not start a drag; back to Qt's own value in flat.
    void ApplyDragDistance();
    QTimer list_nav_timer;
    bool list_nav_sent = false;
    bool list_nav_logged = false;
    QElapsedTimer list_game_chosen; ///< the game list last started a game (GameChosen)
    int qt_drag_distance = -1;       ///< Qt's own start-drag distance

    // AzaharFrame keyboard: the headset keyboard's keys typed into the focused widget, and the
    // keyboard opened by a click into a text field and closed when no text field has the keys.
    void StartKeyboard();
    void TypeKey(const FrameXr::KeyboardEvent& e);
    /// The window keys go to: the open popup, the modal dialog, the topmost dialog, the main one.
    QWidget* KeyTarget() const;
    /// `clicked`: a left click was just let go at last_global.
    void CheckTextFocus(bool clicked);
    QTimer focus_timer; ///< notices a text field losing the keys without a click
    bool text_focus = false;
};
