#include "NoteManager.h"
#include <QPointer>
#include <algorithm>
#include "../platform/ScreenFit.h"
#include "../ui/NoteWidget.h"
#include "Settings.h"
#include "TaskStore.h"
namespace kl {
namespace {
Entity presentedTask(TaskStore* store, const QString& id) {
    Entity task = store->entity(id);
    const DesktopNote desktop = store->desktopNote(id);
    if (!desktop.id.isEmpty()) {
        task.color = desktop.color;
        task.geometry = desktop.geometry;
        task.zOrder = desktop.zOrder;
        task.layer = desktop.layer;
    }
    return task;
}
}  // namespace
NoteManager::NoteManager(TaskStore* store, QObject* parent) : QObject(parent), m_store(store) {
    connect(store, &TaskStore::taskChanged, this, &NoteManager::syncTask);
    connect(store, &TaskStore::desktopNoteChanged, this, &NoteManager::syncTask);
    connect(store, &TaskStore::tasksReset, this, &NoteManager::restoreAll);
    connect(store, &TaskStore::attachmentsChanged, this, [this](QString id) {
        if (NoteWidget* note = m_notes.value(id))
            note->refreshAttachments();
    });
}
NoteManager::~NoteManager() {
    qDeleteAll(m_notes);
}
bool NoteManager::restoreAll() {
    if (m_restoreFrozen) return true;
    const auto ids = m_notes.keys();
    for (QString id : ids)
        syncTask(id);
    for (const Entity& task : m_store->entities())
        syncTask(task.id);
    return true;
}
void NoteManager::syncTask(QString id) {
    // finishEditing 的同步保存尚未结束时，等最外层取得真实结果后再刷新或关窗。
    if (m_restoreFrozen || m_finishing.contains(id)) return;
    const Entity task = presentedTask(m_store, id);
    const DesktopNote desktop = m_store->desktopNote(id);
    NoteWidget* window = m_notes.value(id, nullptr);
    // 归档清单的任务退出桌面活动投影；desktop_notes 行保留，取消归档后由 restoreAll 恢复。
    if (task.id.isEmpty() || task.kind != EntityKind::Task || desktop.id.isEmpty() || !desktop.open
        || task.deleted || task.status != TaskStatus::Active || m_store->isListArchived(task.listId)) {
        if (window) {
            // 落盘期间 taskChanged 会重入 syncTask 的本分支；重入时让最外层继续，
            // 保存失败保留窗口，成功后再移除投影。
            if (!finishNoteEditing(window)) return;
            if (m_notes.value(id) == window) {
                m_notes.remove(id);
                window->hide();
                window->deleteLater();
            }
        }
        return;
    }
    if (window) {
        window->applyTask(task);
        return;
    }
    Entity presentation = task;
    presentation.geometry = ScreenFit::fit(task.geometry);
    window = new NoteWidget(presentation);
    window->setStore(m_store);
    m_notes.insert(id, window);
    connect(window, &NoteWidget::activated, this, [this](NoteWidget* note) { m_active = note; });
    connect(window, &NoteWidget::saveRequested, this, &NoteManager::handleSave);
    connect(window, &NoteWidget::desktopStateRequested, this, &NoteManager::handleDesktopSave);
    connect(window, &NoteWidget::taskOpenRequested, this, &NoteManager::taskOpenRequested);
    connect(window, &NoteWidget::newNoteRequested, this, [this]() { createNote(); });
    connect(window, &NoteWidget::completionRequested, this, [this](QString id, bool completed) {
        NoteWidget* note = m_notes.value(id);
        if (!note) return;
        if (!finishNoteEditing(note)) {
            if (m_notes.value(id) == note)
                note->applyTask(presentedTask(m_store, id));
            return;
        }
        if (!m_store->setCompleted(id, completed)) {
            note = m_notes.value(id);
            if (note) {
                note->reportSaveError(QStringLiteral("更新完成状态失败，内容已保留，点击重试"));
                note->applyTask(presentedTask(m_store, id));
            }
        }
    });
    connect(window, &NoteWidget::trashRequested, this, [this](QString id) {
        NoteWidget* note = m_notes.value(id);
        if (!note) return;
        if (!finishNoteEditing(note)) return;
        if (!m_store->trashTask(id) && m_notes.value(id) == note)
            note->reportSaveError(QStringLiteral("移入回收站失败，内容已保留，点击重试"));
    });
    connect(window, &NoteWidget::closeRequested, this, [this](NoteWidget* note) {
        closeNote(note);
    });
    connect(window, &NoteWidget::checklistToggled, this, [this](QString id, int index, bool completed) {
        Entity task = m_store->entity(id);
        if (index >= 0 && index < task.checklist.size()) {
            task.checklist[index].done = completed;
            if (!m_store->saveTask(task)) {
                if (NoteWidget* note = m_notes.value(id))
                    note->reportSaveError(QStringLiteral("检查项保存失败，内容已保留，点击重试"));
            }
        }
    });
    if (!m_hidden)
        window->show();
}
void NoteManager::handleSave(NoteWidget* window) {
    if (m_restoreFrozen || !window) return;
    const QString id = window->id();
    const Entity current = m_store->entity(id);
    if (current.id.isEmpty())
        return;
    if (window->conflictsWith(current)) {
        window->reportConflict();
        return;
    }
    const bool titleDirty = window->titleDirty();
    const bool bodyDirty = window->descriptionDirty();
    if (!titleDirty && !bodyDirty) {
        Entity saved = presentedTask(m_store, id);
        const Entity snapshot = window->snapshot();
        saved.color = snapshot.color;
        saved.geometry = snapshot.geometry;
        saved.zOrder = snapshot.zOrder;
        saved.layer = snapshot.layer;
        window->applySaved(saved);
        return;
    }
    Entity updated = current;
    if (titleDirty) {
        const QString title = window->draftTitle().trimmed();
        if (title.isEmpty()) {
            window->reportSaveError(QStringLiteral("标题不能为空，草稿已保留"));
            return;
        }
        updated.title = title;
    }
    if (bodyDirty)
        updated.body = window->draftBody();
    const bool changed = updated.title != current.title || updated.body != current.body;
    if (changed && !m_store->saveTask(updated)) {
        if (m_store->lastError().contains(QStringLiteral("重新加载")))
            window->reportConflict();
        else
            window->reportSaveError(QStringLiteral("保存失败，内容仍在，点击重试"));
        return;
    }
    Entity saved = presentedTask(m_store, id);
    const Entity snapshot = window->snapshot();
    saved.color = snapshot.color;
    saved.geometry = snapshot.geometry;
    saved.zOrder = snapshot.zOrder;
    saved.layer = snapshot.layer;
    window->applySaved(saved);
}
void NoteManager::handleDesktopSave(NoteWidget* window) {
    if (m_restoreFrozen || !window) return;
    const QString id = window->id();
    const DesktopNote existing = m_store->desktopNote(id);
    if (existing.id.isEmpty()) {
        window->applyDesktopSaved();
        return;
    }
    const Entity snapshot = window->snapshot();
    if (existing.color == snapshot.color && existing.geometry == snapshot.geometry
        && existing.zOrder == snapshot.zOrder && existing.layer == snapshot.layer
        && existing.open) {
        window->applyDesktopSaved();
        return;
    }
    if (!m_store->saveDesktopState(id, snapshot.color, snapshot.geometry, snapshot.zOrder,
                                  snapshot.layer, existing.open)) {
        window->reportDesktopSaveError(QStringLiteral("便签外观保存失败，点击重试"));
        return;
    }
    window->applyDesktopSaved();
}
NoteWidget* NoteManager::createNote() {
    if (m_restoreFrozen) return nullptr;
    const QString id = m_store->createTask(QStringLiteral("新建桌面便签"));
    if (id.isEmpty())
        return nullptr;
    if (!m_store->saveDesktopState(id, NoteColor::Yellow, ScreenFit::defaultGeometry(m_notes.size()),
                                   0, Settings::instance().defaultLayer(), true))
        return nullptr;
    NoteWidget* window = m_notes.value(id);
    if (window) {
        window->raiseTemporarily();
        window->focusEditor();
    }
    return window;
}
void NoteManager::showAll() {
    if (m_restoreFrozen) return;
    m_hidden = false;
    QList<NoteWidget*> ordered = m_notes.values();
    std::stable_sort(ordered.begin(), ordered.end(), [](NoteWidget* a, NoteWidget* b) {
        return a->zOrder() < b->zOrder();
    });
    for (auto* window : ordered) {
        window->show();
        window->raise();
    }
}
void NoteManager::hideAll() {
    m_hidden = true;
    for (auto* window : m_notes)
        window->hide();
}
void NoteManager::closeNote(NoteWidget* window) {
    if (m_restoreFrozen || !window) return;
    if (!finishNoteEditing(window))
        return;
    const Entity snapshot = window->snapshot();
    if (!m_store->saveDesktopState(window->id(), snapshot.color, snapshot.geometry,
                                   snapshot.zOrder, snapshot.layer, false)) {
        window->reportDesktopSaveError(QStringLiteral("关闭便签失败，内容已保留，点击重试"));
        return;
    }
    window->applyDesktopSaved();
}
bool NoteManager::finishNoteEditing(NoteWidget* window) {
    if (!window) return true;
    const QString id = window->id();
    // 内层尚不知道保存结果，不能把“正在保存”当作成功并提前关窗。
    if (m_finishing.contains(id)) return false;
    m_finishing.insert(id);
    const bool ok = window->finishEditing();
    m_finishing.remove(id);
    return ok;
}
void NoteManager::deleteActive() {
    closeNote(m_active);
}
NoteLayer NoteManager::cycleLayerForActive() {
    if (m_restoreFrozen) return m_active ? m_active->layer() : Settings::instance().defaultLayer();
    return m_active ? m_active->cycleLayer() : Settings::instance().defaultLayer();
}
void NoteManager::applyLayerToAll(NoteLayer layer) {
    if (m_restoreFrozen) return;
    for (auto* window : m_notes)
        window->setLayer(layer);
}
bool NoteManager::flushAll() {
    if (m_restoreFrozen) return false;
    bool ok = true;
    const auto windows = m_notes.values();
    for (NoteWidget* window : windows) {
        QPointer<NoteWidget> guard(window);
        if (!finishNoteEditing(window)) {
            ok = false;
            continue;
        }
        if (!guard)
            continue;
        const Entity snapshot = window->snapshot();
        const DesktopNote desktop = m_store->desktopNote(window->id());
        const bool changed = desktop.color != snapshot.color || desktop.geometry != snapshot.geometry
            || desktop.zOrder != snapshot.zOrder || desktop.layer != snapshot.layer;
        if (changed && !m_store->saveDesktopState(window->id(), snapshot.color, snapshot.geometry,
                                                  snapshot.zOrder, snapshot.layer, desktop.open))
            ok = false;
        if (guard)
            window->applyDesktopSaved();
    }
    return ok;
}
void NoteManager::setRestoreFrozen(bool frozen) {
    m_restoreFrozen = frozen;
    for (auto* window : m_notes) window->setEnabled(!frozen);
}
void NoteManager::closeAllForRestore() {
    const auto windows = m_notes.values(); m_notes.clear(); m_active.clear();
    for (auto* window : windows) { window->hide(); delete window; }
}
}  // namespace kl
