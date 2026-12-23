// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR desktop: Azahar VR's src/citra_qt/frame_pad_nav.cpp (46c7a78ba, GPLv3+, AzaharFrame
// contributors): its stepping, focus ring and reach check as they are; its SDL reading, VR-window
// hooks and binding listeners are left out (pad_nav.h).

#include "vr/qt/pad_nav.h"
#include "vr/qt/pad_keyboard.h"
#include "vr/log.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include <QtCore/QCoreApplication>
#include <QtCore/QTimer>
#include <QtGui/QContextMenuEvent>
#include <QtGui/QKeyEvent>
#include <QtGui/QPainter>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QAbstractItemView>
#include <QtWidgets/QAbstractScrollArea>
#include <QtWidgets/QAbstractSlider>
#include <QtWidgets/QAbstractSpinBox>
#include <QtWidgets/QApplication>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListView>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QTextEdit>
#include <QtWidgets/QTreeView>

namespace PSXR::VR::QtUi
{
namespace
{
QString KeyText(int key)
{
  switch (key)
  {
  case Qt::Key_Return:
    return QStringLiteral("\r");
  case Qt::Key_Space:
    return QStringLiteral(" ");
  case Qt::Key_Escape:
    return QString(QChar(0x1b));
  case Qt::Key_Tab:
  case Qt::Key_Backtab:
    return QStringLiteral("\t");
  default:
    return {};
  }
}

bool IsText(const QWidget* w) {
    return qobject_cast<const QLineEdit*>(w) || qobject_cast<const QTextEdit*>(w) ||
           qobject_cast<const QPlainTextEdit*>(w);
}

/// The scroll area the focus is in (not a list's own), else the window's biggest visible one.
QAbstractScrollArea* ScrollAreaFor(QWidget* window, QWidget* focus) {
    for (QWidget* w = focus; w && w != window; w = w->parentWidget()) {
        if (auto* area = qobject_cast<QAbstractScrollArea*>(w)) {
            if (area->verticalScrollBar() && area->verticalScrollBar()->maximum() > 0) {
                return area;
            }
        }
    }
    QAbstractScrollArea* best = nullptr;
    int best_area = 0;
    for (auto* area : window->findChildren<QAbstractScrollArea*>()) {
        if (!area->isVisible() || !area->verticalScrollBar() ||
            area->verticalScrollBar()->maximum() <= 0) {
            continue;
        }
        const int size = area->width() * area->height();
        if (size > best_area) {
            best_area = size;
            best = area;
        }
    }
    return best;
}

/// The focused widget shown whole: every scroll area it sits in moves to it.
void ShowFocus(QWidget* window) {
    QWidget* focus = window ? window->focusWidget() : nullptr;
    if (!focus) {
        return;
    }
    for (QWidget* w = focus->parentWidget(); w && w != window; w = w->parentWidget()) {
        if (auto* area = qobject_cast<QScrollArea*>(w)) {
            area->ensureWidgetVisible(focus, 16, 16);
        }
    }
}

/// The next visible row of a list (QListView hides rows; Configure's page list does).
int NextListRow(const QListView* list, int row, int step) {
    const QAbstractItemModel* model = list->model();
    if (!model) {
        return -1;
    }
    const QModelIndex root = list->rootIndex();
    for (int r = row + step; r >= 0 && r < model->rowCount(root); r += step) {
        if (!list->isRowHidden(r)) {
            return r;
        }
    }
    return -1;
}

/// Where a widget is in its window. A checkable group box is its title's check box (the
/// group's controls are inside its rect).
QRect InWindow(const QWidget* w, const QWidget* window) {
    QRect r(w->mapTo(window, QPoint(0, 0)), w->size());
    if (qobject_cast<const QGroupBox*>(w)) {
        r.setHeight(std::min(r.height(), w->fontMetrics().height() + 8));
    }
    return r;
}

/// A control the pad stops on: it takes focus, shows and is enabled. Scroll areas that hold a
/// page (their controls are the stops) and scroll bars are not.
bool PadStop(const QWidget* w) {
    // PSXR: a segmented row's choices are each a stop (Qt takes Tab off the unchecked buttons of
    // an exclusive group; the pad goes to each one).
    const auto* button = qobject_cast<const QAbstractButton*>(w);
    // (the game list's system chips are auto-exclusive the same way, with no group)
    const bool choice = button && ((button->group() && (w->focusPolicy() & Qt::ClickFocus)) ||
                                   (button->autoExclusive() && button->isCheckable()));
    return w->isVisible() && w->isEnabled() && ((w->focusPolicy() & Qt::TabFocus) || choice) &&
           !w->focusProxy() && !qobject_cast<const QScrollArea*>(w) &&
           !qobject_cast<const QScrollBar*>(w) &&
           !qobject_cast<const QTabBar*>(w->parentWidget()) && // a tab bar's scroll arrows
           w->objectName() != QStringLiteral("psxrPadFocusRing");
}

/// The part of `w` its scroll areas show, unless `focus` is in the same scroll area (then the
/// pad scrolls to it): a page's control scrolled out of sight is no neighbour of OK.
QRect Shown(const QWidget* w, const QWidget* focus, const QWidget* window, QRect r) {
    for (const QWidget* p = w->parentWidget(); p && p != window; p = p->parentWidget()) {
        if (const auto* area = qobject_cast<const QAbstractScrollArea*>(p)) {
            if (area->isAncestorOf(focus)) {
                break;
            }
            const QWidget* vp = area->viewport();
            r &= QRect(vp->mapTo(window, QPoint(0, 0)), vp->size());
        }
    }
    return r;
}

/// The D-pad's step: the nearest widget that takes focus in that direction (as it looks, not
/// the .ui files' Tab order). nullptr when there is none.
QWidget* SpatialNext(QWidget* window, QWidget* focus, NavAction action) {
    const QRect from = InWindow(focus, window);
    // Inside a scroll area its own controls come first (the pad scrolls through it), then the
    // rest of the window: a list's hidden rows before the buttons under it.
    const QWidget* inner = nullptr;
    for (const QWidget* p = focus->parentWidget(); p && p != window && !inner;
         p = p->parentWidget()) {
        if (qobject_cast<const QAbstractScrollArea*>(p)) {
            inner = p;
        }
    }
    // PSXR online: Down from a page's tabs goes into the page, never to a list beside it that is nearer.
    if (qobject_cast<const QTabBar*>(focus) && action == NavAction::Down) {
        inner = focus->parentWidget();
    }
    QWidget* best = nullptr;
    long long best_score = 0;
    for (QWidget* w : window->findChildren<QWidget*>()) {
        if (w == focus || !PadStop(w) ||
            // a control's own parts; a group box's controls are their own
            (focus->isAncestorOf(w) && !qobject_cast<QGroupBox*>(focus)) ||
            (w->isAncestorOf(focus) && !qobject_cast<QGroupBox*>(w))) {
            continue;
        }
        const QRect r = Shown(w, focus, window, InWindow(w, window));
        if (r.isEmpty()) {
            continue;
        }
        long long along = 0;  // how far in the direction
        long long across = 0; // how far off to the side (0 when they overlap)
        const auto gap = [](int a0, int a1, int b0, int b1) {
            return b1 < a0 ? a0 - b1 : (b0 > a1 ? b0 - a1 : 0);
        };
        switch (action) {
        case NavAction::Down:
            if (r.center().y() <= from.center().y() || r.bottom() <= from.bottom()) {
                continue;
            }
            along = std::max(0, r.top() - from.bottom());
            across = gap(from.left(), from.right(), r.left(), r.right());
            break;
        case NavAction::Up:
            if (r.center().y() >= from.center().y() || r.top() >= from.top()) {
                continue;
            }
            along = std::max(0, from.top() - r.bottom());
            across = gap(from.left(), from.right(), r.left(), r.right());
            break;
        case NavAction::Right:
            if (r.center().x() <= from.center().x() || r.right() <= from.right()) {
                continue;
            }
            along = std::max(0, r.left() - from.right());
            across = gap(from.top(), from.bottom(), r.top(), r.bottom());
            break;
        case NavAction::Left:
            if (r.center().x() >= from.center().x() || r.left() >= from.left()) {
                continue;
            }
            along = std::max(0, from.left() - r.right());
            across = gap(from.top(), from.bottom(), r.top(), r.bottom());
            break;
        default:
            return nullptr;
        }
        if ((action == NavAction::Left || action == NavAction::Right) && across > 0) {
            continue; // Left and Right stay in the row (ReadingNext goes on from its ends)
        }
        // Off to the side counts more than far on: a row's next widget before a far one
        // straight ahead, the next row's nearest before the end of this one.
        long long score = along + across * 3;
        if (inner && !inner->isAncestorOf(w)) {
            score += 1'000'000'000; // outside the focus's scroll area: only when nothing inside
        }
        if (!best || score < best_score) {
            best = w;
            best_score = score;
        }
    }
    return best;
}

/// Left or Right at a row's end: the next (previous) control in reading order (top to bottom,
/// left to right), so Right pressed again and again reaches every control. No wrap.
QWidget* ReadingNext(QWidget* window, QWidget* focus, bool forward) {
    std::vector<std::pair<QRect, QWidget*>> all;
    for (QWidget* w : window->findChildren<QWidget*>()) {
        if (w == focus || PadStop(w)) {
            all.emplace_back(InWindow(w, window), w);
        }
    }
    // Rows: by top; a control that starts above the row's first control's middle joins it.
    // (Azahar VR c00087c07: the old comparison was no strict order, and std::sort could lose
    // controls.)
    std::stable_sort(all.begin(), all.end(),
                     [](const auto& x, const auto& y) { return x.first.top() < y.first.top(); });
    std::vector<int> row(all.size(), 0);
    for (std::size_t i = 1, start = 0; i < all.size(); i++) {
        if (all[i].first.top() >= all[start].first.center().y()) {
            start = i;
            row[i] = row[i - 1] + 1;
        } else {
            row[i] = row[start];
        }
    }
    std::vector<std::size_t> order(all.size());
    for (std::size_t i = 0; i < order.size(); i++) {
        order[i] = i;
    }
    std::stable_sort(order.begin(), order.end(), [&](std::size_t x, std::size_t y) {
        return row[x] != row[y] ? row[x] < row[y] : all[x].first.left() < all[y].first.left();
    });
    std::vector<std::pair<QRect, QWidget*>> sorted;
    for (const std::size_t i : order) {
        sorted.push_back(all[i]);
    }
    all = std::move(sorted);
    const auto at =
        std::find_if(all.begin(), all.end(), [focus](const auto& e) { return e.second == focus; });
    if (at == all.end()) {
        return nullptr;
    }
    if (forward) {
        return at + 1 == all.end() ? nullptr : (at + 1)->second;
    }
    return at == all.begin() ? nullptr : (at - 1)->second;
}

/// The D-pad's step from `focus`: spatial, and for Left and Right reading order past the row.
QWidget* PadNext(QWidget* window, QWidget* focus, NavAction action) {
    if (QWidget* next = SpatialNext(window, focus, action)) {
        return next;
    }
    if (action == NavAction::Left || action == NavAction::Right) {
        return ReadingNext(window, focus, action == NavAction::Right);
    }
    return nullptr;
}

class FocusRing : public QWidget {
public:
    explicit FocusRing(QWidget* parent) : QWidget(parent) {
        setObjectName(QStringLiteral("psxrPadFocusRing"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_TranslucentBackground);
        setFocusPolicy(Qt::NoFocus);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(palette().color(QPalette::Highlight), 3.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5), 4.0, 4.0);
    }
};


}  // namespace

PadNav::PadNav(QWidget* main_window, QObject* parent) : QObject(parent), main(main_window)
{
  qApp->installEventFilter(this);
}

PadNav::~PadNav()
{
  qApp->removeEventFilter(this);
  delete ring.data();
}

bool PadNav::eventFilter(QObject* object, QEvent* event)
{
  // A click or a key from the keyboard: the mouse and keyboard lead, the ring goes.
  if (event->type() == QEvent::MouseButtonPress || (event->type() == QEvent::KeyPress && event->spontaneous()))
  {
    if (ring_wanted)
    {
      ring_wanted = false;
      QTimer::singleShot(0, this, [this] { UpdateRing(); });
    }
  }
  return QObject::eventFilter(object, event);
}

QWidget* PadNav::Target() const
{
  if (QWidget* popup = QApplication::activePopupWidget())
    return popup;
  if (QWidget* modal = QApplication::activeModalWidget())
    return modal;
  if (QWidget* window = QApplication::activeWindow())
    return window;
  return main;
}

void PadNav::Key(QWidget* window, int key, Qt::KeyboardModifiers mods)
{
  // To the focused widget, as the keyboard's key would go (Azahar sends it to the QWindow).
  QWidget* to = QApplication::focusWidget();
  if (!to || (window && to->window() != window->window() && !QApplication::activePopupWidget()))
    to = window ? (window->focusWidget() ? window->focusWidget() : window) : nullptr;
  if (!to)
    return;
  const QString text = KeyText(key);
  QKeyEvent press(QEvent::KeyPress, key, mods, text);
  QCoreApplication::sendEvent(to, &press);
  QKeyEvent release(QEvent::KeyRelease, key, mods, text);
  QCoreApplication::sendEvent(to, &release);
}

void PadNav::Apply(NavAction action)
{
  QWidget* target = Target();
  if (!target)
    return;
  ring_wanted = true;
  QTimer::singleShot(0, this, [this] { UpdateRing(); }); // after the step
  QWidget* window = target->window();
  const bool popup = QApplication::activePopupWidget() != nullptr;
  QWidget* focus = popup ? QApplication::focusWidget() : window->focusWidget();
  switch (action)
  {
  case NavAction::Up:
  case NavAction::Down:
  case NavAction::Left:
  case NavAction::Right:
    Move(window, focus, action);
    break;
  case NavAction::Accept:
    Accept(window, focus);
    break;
  case NavAction::Back:
    Back(window);
    break;
  case NavAction::Options:
    if (!popup)
      Options(focus);
    break;
  case NavAction::PrevTab:
  case NavAction::NextTab:
    if (!popup)
      ChangeTab(window, focus, action == NavAction::NextTab ? 1 : -1);
    break;
  case NavAction::PageUp:
  case NavAction::PageDown:
    if (!popup)
      Page(window, focus, action == NavAction::PageDown ? 1 : -1);
    break;
  case NavAction::MenuBar:
    OpenMenuBar(window);
    break;
  }
}

int PadNav::Reachable(QWidget* window, int* total, QStringList* missed) {
    std::vector<QWidget*> all;
    for (QWidget* w : window->findChildren<QWidget*>()) {
        if (PadStop(w)) {
            all.push_back(w);
        }
    }
    *total = static_cast<int>(all.size());
    if (all.empty()) {
        return 0;
    }
    QWidget* start = window->focusWidget();
    if (!start || std::find(all.begin(), all.end(), start) == all.end()) {
        start = all.front();
    }
    std::vector<QWidget*> seen{start};
    for (std::size_t i = 0; i < seen.size(); i++) {
        for (const NavAction a :
             {NavAction::Up, NavAction::Down, NavAction::Left, NavAction::Right}) {
            QWidget* next = PadNext(window, seen[i], a);
            if (next && std::find(seen.begin(), seen.end(), next) == seen.end()) {
                seen.push_back(next);
            }
        }
    }
    for (QWidget* w : all) {
        if (std::find(seen.begin(), seen.end(), w) == seen.end() && missed) {
            QString name = QString::fromLatin1(w->metaObject()->className());
            if (auto* b = qobject_cast<QAbstractButton*>(w); b && !b->text().isEmpty()) {
                name += QStringLiteral(" \"") + b->text() + QLatin1Char('"');
            } else if (!w->objectName().isEmpty()) {
                name += QLatin1Char(' ') + w->objectName();
            }
            const QRect r = InWindow(w, window);
            missed->push_back(name + QStringLiteral(" at %1,%2 %3x%4")
                                         .arg(r.x())
                                         .arg(r.y())
                                         .arg(r.width())
                                         .arg(r.height()));
        }
    }
    return static_cast<int>(std::count_if(all.begin(), all.end(), [&seen](QWidget* w) {
        return std::find(seen.begin(), seen.end(), w) != seen.end();
    }));
}


void PadNav::UpdateRing() {
    QWidget* target = active && ring_wanted ? Target() : nullptr;
    QWidget* window = target ? target->window() : nullptr;
    QWidget* focus = window && !QApplication::activePopupWidget() ? window->focusWidget() : nullptr;
    if (!focus || focus == window || !focus->isVisible() || focus->inherits("DisplayWidget")) {
        if (ring) {
            ring->hide();
        }
        return;
    }
    if (!ring || ring->window() != window) {
        delete ring.data();
        ring = new FocusRing(window);
        m_ring = ring;
    }
    QRect r(focus->mapTo(window, QPoint(0, 0)), focus->size());
    r.adjust(-3, -3, 3, 3);
    // Within the scroll area the focus is in (a page's edge clips it, as it clips the widget)
    for (QWidget* w = focus->parentWidget(); w && w != window; w = w->parentWidget()) {
        if (auto* area = qobject_cast<QAbstractScrollArea*>(w)) {
            QWidget* vp = area->viewport();
            r &= QRect(vp->mapTo(window, QPoint(0, 0)), vp->size());
        }
    }
    if (r.isEmpty()) {
        ring->hide();
        return;
    }
    if (ring->geometry() != r) {
        ring->setGeometry(r);
    }
    ring->raise();
    ring->show();
}


void PadNav::Move(QWidget* window, QWidget* focus, NavAction action) {
    const bool up = action == NavAction::Up;
    const bool down = action == NavAction::Down;
    const bool left = action == NavAction::Left;
    const bool right = action == NavAction::Right;
    const int arrow = up ? Qt::Key_Up : down ? Qt::Key_Down : left ? Qt::Key_Left : Qt::Key_Right;
    // Leaving the focused widget: the nearest one that way, else the Tab order.
    const auto tab = [&](bool forward) {
        if (focus) {
            // At the window's edge it stays (Tab would wrap around to the far side).
            if (QWidget* next = PadNext(window, focus, action)) {
                next->setFocus(forward ? Qt::TabFocusReason : Qt::BacktabFocusReason);
                ShowFocus(window);
            }
            return;
        }
        Key(focus ? focus->window() : window, forward ? Qt::Key_Tab : Qt::Key_Backtab,
            forward ? Qt::NoModifier : Qt::ShiftModifier);
        ShowFocus(window);
    };
    if (QApplication::activePopupWidget() ||
        (qobject_cast<QMainWindow*>(window) &&
         static_cast<QMainWindow*>(window)->menuBar()->activeAction())) {
        Key(QApplication::activePopupWidget() ? QApplication::activePopupWidget() : window, arrow);
        return;
    }
    if (!focus) {
        tab(true);
        return;
    }
    if (auto* tree = qobject_cast<QTreeView*>(focus)) {
        const QModelIndex cur = tree->currentIndex();
        if (!cur.isValid()) {
            Key(window, Qt::Key_Down);
        } else if (down && !tree->indexBelow(cur).isValid()) {
            tab(true);
        } else if (up && !tree->indexAbove(cur).isValid()) {
            tab(false);
        } else if (left && !(tree->model()->hasChildren(cur) && tree->isExpanded(cur)) &&
                   !cur.parent().isValid()) {
            tab(false);
        } else if (right && !(tree->model()->hasChildren(cur) && !tree->isExpanded(cur))) {
            tab(true);
        } else {
            Key(window, arrow);
        }
        return;
    }
    if (auto* list = qobject_cast<QListView*>(focus)) {
        const int row = list->currentIndex().row();
        if (left || right) {
            tab(right);
        } else if (NextListRow(list, row, down ? 1 : -1) < 0 && row >= 0) {
            tab(down);
        } else {
            Key(window, arrow);
        }
        return;
    }
    if (auto* view = qobject_cast<QAbstractItemView*>(focus)) { // tables
        // PSXR qt-cores: up from the first row leaves the table (pcsx2-qt's game list: to the
        // system chips above it), as the tree's and the list's edges do.
        const QModelIndex cur = view->currentIndex();
        const int rows = view->model() ? view->model()->rowCount(view->rootIndex()) : 0;
        if (up && (!cur.isValid() || cur.row() == 0)) {
            tab(false);
        } else if (down && cur.isValid() && cur.row() == rows - 1) {
            tab(true);
        } else {
            Key(window, arrow);
        }
        return;
    }
    if (qobject_cast<QTabBar*>(focus) || qobject_cast<QAbstractSlider*>(focus)) {
        if (left || right) {
            Key(window, arrow);
        } else {
            tab(down);
        }
        return;
    }
    if (qobject_cast<QAbstractSpinBox*>(focus)) {
        if (left || right) {
            Key(window, right ? Qt::Key_Up : Qt::Key_Down); // the value
        } else {
            tab(down);
        }
        return;
    }
    if (auto* combo = qobject_cast<QComboBox*>(focus)) {
        if ((left || right) && combo->isEnabled()) {
            Key(window, right ? Qt::Key_Down : Qt::Key_Up); // the next or previous choice
        } else {
            tab(down);
        }
        return;
    }
    tab(down || right);
}

void PadNav::Accept(QWidget* window, QWidget* focus) {
    if (QWidget* popup = QApplication::activePopupWidget()) {
        Key(popup, Qt::Key_Return);
        return;
    }
    if (auto* mw = qobject_cast<QMainWindow*>(window); mw && mw->menuBar()->activeAction()) {
        Key(window, Qt::Key_Return);
        return;
    }
    if (!focus) {
        return;
    }
    if (auto* view = qobject_cast<QAbstractItemView*>(focus)) {
        const QModelIndex cur = view->currentIndex();
        if (cur.isValid() && (cur.flags() & Qt::ItemIsUserCheckable)) {
            Key(window, Qt::Key_Space);
        } else if (qobject_cast<QListWidget*>(focus) &&
                   focus->objectName() == QStringLiteral("settingsCategory")) {
            Key(window, Qt::Key_Tab); // Configure's page list: into the page
            ShowFocus(window);
        } else {
            Key(window, Qt::Key_Return);
        }
        return;
    }
    if (auto* combo = qobject_cast<QComboBox*>(focus)) {
        combo->showPopup();
        return;
    }
    if (auto* button = qobject_cast<QAbstractButton*>(focus)) {
        button->animateClick();
        return;
    }
    if (qobject_cast<QTabBar*>(focus)) {
        Key(window, Qt::Key_Tab);
        ShowFocus(window);
        return;
    }
    if (auto* line = qobject_cast<QLineEdit*>(focus); line && !line->isReadOnly()) {
        PadKeyboard::Edit(line); // the pad's keyboard (Azahar VR c00087c07)
        return;
    }
    if (IsText(focus) || qobject_cast<QAbstractSpinBox*>(focus) ||
        qobject_cast<QAbstractSlider*>(focus)) {
        return; // Return here would press the dialog's OK
    }
    Key(window, Qt::Key_Space);
}


void PadNav::Options(QWidget* focus) {
    if (!focus) {
        return;
    }
    QWidget* receiver = focus;
    QPoint at = focus->rect().center();
    if (auto* view = qobject_cast<QAbstractItemView*>(focus)) {
        receiver = view->viewport();
        const QModelIndex cur = view->currentIndex();
        at = cur.isValid() ? view->visualRect(cur).center() : receiver->rect().center();
    }
    QContextMenuEvent e(QContextMenuEvent::Keyboard, at, receiver->mapToGlobal(at));
    QCoreApplication::sendEvent(receiver, &e);
}

void PadNav::ChangeTab(QWidget* window, QWidget* focus, int step) {
    QTabWidget* tabs = nullptr;
    for (QWidget* w = focus; w && w != window && !tabs; w = w->parentWidget()) {
        tabs = qobject_cast<QTabWidget*>(w);
    }
    if (!tabs) {
        int best = 0;
        for (auto* t : window->findChildren<QTabWidget*>()) {
            const int size = t->width() * t->height();
            if (t->isVisible() && size > best) {
                best = size;
                tabs = t;
            }
        }
    }
    const auto usable = [](const QTabWidget* t, int i) {
        return t->isTabEnabled(i) && t->isTabVisible(i);
    };
    if (tabs) {
        for (int i = tabs->currentIndex() + step; i >= 0 && i < tabs->count(); i += step) {
            if (usable(tabs, i)) {
                tabs->setCurrentIndex(i);
                tabs->tabBar()->setFocus(Qt::TabFocusReason);
                return;
            }
        }
    }
    // pcsx2-qt's settings window (Azahar: Configure's selectorList): past its last tab, the next page in its list
    auto* pages = window->findChild<QListWidget*>(QStringLiteral("settingsCategory"));
    if (!pages || !pages->isVisible()) {
        return;
    }
    const int row = NextListRow(pages, pages->currentRow(), step);
    if (row < 0) {
        return;
    }
    pages->setCurrentRow(row);
    if (tabs) {
        for (int i = step > 0 ? 0 : tabs->count() - 1; i >= 0 && i < tabs->count(); i += step) {
            if (usable(tabs, i)) {
                tabs->setCurrentIndex(i);
                break;
            }
        }
        tabs->tabBar()->setFocus(Qt::TabFocusReason);
    }
}

void PadNav::Page(QWidget* window, QWidget* focus, int step) {
    if (QAbstractScrollArea* area = ScrollAreaFor(window, focus)) {
        area->verticalScrollBar()->triggerAction(step > 0 ? QAbstractSlider::SliderPageStepAdd
                                                          : QAbstractSlider::SliderPageStepSub);
    }
}


void PadNav::ScrollBy(float stick, float dt_s) {
    QWidget* target = Target();
    if (!target || QApplication::activePopupWidget()) {
        return;
    }
    QWidget* window = target->window();
    QAbstractScrollArea* area = ScrollAreaFor(window, window->focusWidget());
    if (!area) {
        return;
    }
    // Up to about two screens a second at full tilt, slower near the dead zone.
    const float speed = 2.0f * static_cast<float>(area->viewport()->height()) * stick * stick;
    scroll_rest += (stick > 0 ? -speed : speed) * dt_s;
    const int px = static_cast<int>(scroll_rest);
    if (px != 0) {
        scroll_rest -= static_cast<float>(px);
        QScrollBar* bar = area->verticalScrollBar();
        bar->setValue(bar->value() + px);
    }
}


void PadNav::OpenMenuBar(QWidget* window) {
    if (QWidget* popup = QApplication::activePopupWidget()) {
        if (qobject_cast<QMenu*>(popup)) {
            popup->close(); // tapped again: the menus close
        }
        return;
    }
    auto* mw = qobject_cast<QMainWindow*>(window);
    if (!mw || QApplication::activeModalWidget() || !mw->menuBar()->isVisible()) {
        return;
    }
    QMenuBar* bar = mw->menuBar();
    if (bar->activeAction()) {
        bar->setActiveAction(nullptr);
        return;
    }
    for (QAction* a : bar->actions()) {
        if (a->isVisible() && a->isEnabled() && a->menu()) {
            bar->setActiveAction(a); // opens its menu; the D-pad moves in it and to the next
            return;
        }
    }
}


void PadNav::Back(QWidget* window) {
    if (QWidget* popup = QApplication::activePopupWidget()) {
        Key(popup, Qt::Key_Escape);
        return;
    }
    if (auto* mw = qobject_cast<QMainWindow*>(window)) {
        if (mw->menuBar()->activeAction()) {
            mw->menuBar()->setActiveAction(nullptr);
        }
        return; // the main window itself has nothing to go back from
    }
    Key(window, Qt::Key_Escape); // a dialog: Cancel, a message box: its Escape button
    // PSXR display: PCSX2's settings windows are plain windows, which Escape leaves open: B
    // closes them then (Azahar's window mirror does the same, CloseAfterEscape).
    if (window && window->isVisible() && window->isWindow() && !qobject_cast<QDialog*>(window) &&
        window != main) {
        VR_LOG_INFO("xr: windows: B closes %s (Escape left it open)", window->metaObject()->className());
        window->close();
    }
}

}  // namespace PSXR::VR::QtUi
