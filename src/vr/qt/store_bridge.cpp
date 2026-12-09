// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/qt/store_bridge.h"

#include <QtCore/QMetaObject>

namespace PSXR::VR::QtUi
{
StoreBridge::StoreBridge(SettingsStore& store, QObject* parent) : QObject(parent), m_store(store)
{
  m_subscription = m_store.Subscribe({}, [this](const std::string& key, const SettingValue&) {
    // Queued even on this thread, so a page never changes while its own handler runs. `this` as
    // the context: nothing arrives once the bridge is gone.
    QMetaObject::invokeMethod(
        this, [this, key = QString::fromStdString(key)] { Q_EMIT changed(key); },
        Qt::QueuedConnection);
  });
}

StoreBridge::~StoreBridge()
{
  m_store.Unsubscribe(m_subscription);
}
}  // namespace PSXR::VR::QtUi
