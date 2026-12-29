#include "target_panel.h"

#include <tm_ui/icons.h>

#include <tm_core/arp_lookup.h>
#include <tm_core/target_type.h>
#include <tm_core/wol.h>
#include <tm_session/stored_targets.h>

#include <QAbstractItemView>
#include <QFileDialog>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QItemSelectionModel>
#include <QList>
#include <QMenu>
#include <QPoint>
#include "../target_properties_dialog.h"
#include "../target_properties_xml.h"

#include <QFile>
#include <QMessageBox>

#include <QSettings>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QTreeView>
#include <QVBoxLayout>

namespace opentm::tm_ui {

namespace {

using opentm::tm_core::target_type;
using opentm::tm_core::target_type_string;

constexpr int col_name        = 0;
constexpr int col_status      = 1;
constexpr int column_count    = 2;

constexpr int record_role     = Qt::UserRole + 1;
constexpr int group_type_role = Qt::UserRole + 2;
constexpr int kind_role       = Qt::UserRole + 3;
constexpr int prop_key_role   = Qt::UserRole + 4;

constexpr int kind_search    = 1;
constexpr int kind_group     = 2;
constexpr int kind_target    = 3;
constexpr int kind_property  = 4;

QString group_label(target_type t) {
    switch (t) {
    case target_type::decr_tcp:
        return QObject::tr("PS3_DEH_TCP  (DECR-1000/1400)");
    case target_type::cfw_dex:
        return QObject::tr("PS3_DBG_DEX  (CFW/DEX)");
    case target_type::core_dump:
        return QObject::tr("PS3_CORE_DUMP");
    case target_type::unknown:
        break;
    }
    return QString::fromUtf8(target_type_string(t).data());
}

const QStringList& property_keys() {
    static const QStringList keys = {
        QStringLiteral("address"),
        QStringLiteral("sdk"),
        QStringLiteral("cp"),
        QStringLiteral("boot mode"),
        QStringLiteral("app_home/"),
        QStringLiteral("home dir"),
    };
    return keys;
}

QString initial_property_value(const QString& key, const target_record& r) {
    if (key == QStringLiteral("address"))   return QString("%1:%2").arg(r.host).arg(r.port);
    if (key == QStringLiteral("app_home/")) return r.file_server_dir;
    if (key == QStringLiteral("home dir"))  return r.home_dir;
    return {}; // sdk is blank until live data arrives
}

QString state_icon_name(opentm::tm_core::tcp_connection::state s) {
    using state = opentm::tm_core::tcp_connection::state;
    switch (s) {
    case state::tcp_connecting:
    case state::awaiting_greeting: return QStringLiteral("target-connecting");
    case state::ready:             return QStringLiteral("target-connected");
    case state::error_state:       return QStringLiteral("target-error");
    case state::disconnected:      break;
    }
    return QStringLiteral("target");
}

QList<QStandardItem*> spanned_row(QStandardItem* item) {
    QList<QStandardItem*> row{item};
    for (int c = 1; c < column_count; ++c) {
        auto* spacer = new QStandardItem();
        spacer->setEditable(false);
        spacer->setSelectable(false);
        row.append(spacer);
    }
    return row;
}

} // namespace

target_panel::target_panel(QWidget* parent) : QWidget(parent) {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    model_ = new QStandardItemModel(0, column_count, this);
    model_->setHeaderData(col_name,   Qt::Horizontal, tr("Name"));
    model_->setHeaderData(col_status, Qt::Horizontal, tr("Status"));

    tree_ = new QTreeView(this);
    tree_->setModel(model_);
    tree_->setRootIsDecorated(true);
    tree_->setItemsExpandable(true);
    tree_->setExpandsOnDoubleClick(false);
    tree_->setSelectionBehavior(QAbstractItemView::SelectRows);
    tree_->setSelectionMode(QAbstractItemView::SingleSelection);
    tree_->setAlternatingRowColors(true);
    tree_->header()->setSectionResizeMode(QHeaderView::Interactive);
    tree_->setColumnWidth(col_name,   180);
    tree_->setColumnWidth(col_status, 110);
    outer->addWidget(tree_);

    connect(tree_->selectionModel(), &QItemSelectionModel::selectionChanged, this, &target_panel::on_tree_selection_changed);
    connect(tree_, &QTreeView::doubleClicked, this, &target_panel::on_tree_double_clicked);

    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tree_, &QTreeView::customContextMenuRequested, this, &target_panel::on_tree_context_menu);

    ensure_search_row();
    load_targets();
}

target_panel::~target_panel() = default;

void target_panel::ensure_search_row() {
    auto* root = model_->invisibleRootItem();
    // already there?
    if (root->rowCount() > 0) {
        auto* first = root->child(0, col_name);
        if (first && first->data(kind_role).toInt() == kind_search) return;
    }
    auto* item = new QStandardItem(tr("Search for Targets..."));
    item->setEditable(false);
    item->setIcon(app_icon(QStringLiteral("target-search")));
    item->setData(kind_search, kind_role);
    QFont f = item->font();
    f.setItalic(true);
    item->setFont(f);
    root->insertRow(0, spanned_row(item));
    tree_->setFirstColumnSpanned(0, QModelIndex(), true);
}

bool target_panel::current_target(target_record& out, QPersistentModelIndex* idx_out) const
{
    auto idx = tree_->selectionModel()->currentIndex();
    if (!idx.isValid()) return false;
    // wa;lk up to the target row if the user clicked a property child
    auto name_idx = idx.sibling(idx.row(), col_name);
    auto* it = model_->itemFromIndex(name_idx);
    if (!it) return false;
    if (it->data(kind_role).toInt() == kind_property) {
        auto parent = name_idx.parent();
        if (!parent.isValid()) return false;
        name_idx = parent;
        it = model_->itemFromIndex(name_idx);
        if (!it) return false;
    }
    if (it->data(kind_role).toInt() != kind_target) return false;
    const auto v = it->data(record_role);
    if (!v.isValid()) return false;
    out = from_variant(v);
    if (idx_out) *idx_out = QPersistentModelIndex(name_idx);
    return true;
}

void target_panel::set_status_for(const QPersistentModelIndex& idx, const QString& status)
{
    if (!idx.isValid()) return;
    const auto status_idx = idx.sibling(idx.row(), col_status);
    if (auto* it = model_->itemFromIndex(status_idx)) it->setText(status);
}

void target_panel::set_state_icon_for(const QPersistentModelIndex& idx, opentm::tm_core::tcp_connection::state s)
{
    if (!idx.isValid()) return;
    auto* it = model_->itemFromIndex(idx.sibling(idx.row(), col_name));
    if (!it || it->data(kind_role).toInt() != kind_target) return;
    it->setIcon(app_icon(state_icon_name(s)));
}

void target_panel::populate_properties(QStandardItem* name_item, const target_record& r)
{
    if (!name_item) return;
    // clear and rebuild as its simpler than diffing
    name_item->removeRows(0, name_item->rowCount());
    for (const auto& key : property_keys()) {
        auto* k = new QStandardItem(key);
        k->setEditable(false);
        k->setSelectable(false);
        k->setData(kind_property, kind_role);
        k->setData(key, prop_key_role);
        QFont f = k->font();
        f.setItalic(true);
        k->setFont(f);
        auto* v = new QStandardItem(initial_property_value(key, r));
        v->setEditable(false);
        v->setSelectable(false);

        name_item->appendRow({ k, v });
    }
}

void target_panel::set_property_for(const QPersistentModelIndex& idx,const QString& key, const QString& value)
{
    if (!idx.isValid()) return;
    auto* parent = model_->itemFromIndex(idx);
    if (!parent || parent->data(kind_role).toInt() != kind_target) return;
    for (int row = 0; row < parent->rowCount(); ++row) {
        auto* k = parent->child(row, col_name);
        if (!k || k->data(kind_role).toInt() != kind_property) continue;
        if (k->data(prop_key_role).toString() != key) continue;
        if (auto* v = parent->child(row, col_status)) v->setText(value);
        return;
    }
}

bool target_panel::already_present(const target_record& r) const {
    const auto mac = r.mac.trimmed().toLower();
    for (int row = 0; row < model_->rowCount(); ++row) {
        auto* item = model_->item(row, col_name);
        if (!item || item->data(kind_role).toInt() != kind_target) continue;
        const auto existing = from_variant(item->data(record_role));
        if (!mac.isEmpty() && existing.mac.trimmed().toLower() == mac) return true;
        if (existing.host == r.host && existing.port == r.port) return true;
    }
    return false;
}

QPersistentModelIndex target_panel::append_discovered(const target_record& r) {
    auto idx = append_target_row(r);
    save_targets();
    return idx;
}

void target_panel::select(const QPersistentModelIndex& idx) {
    if (!idx.isValid()) return;
    tree_->selectionModel()->setCurrentIndex(idx, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    tree_->scrollTo(idx);
}

void target_panel::add_target() {
    add_target_dialog dlg(this);
    if (dlg.exec() != QDialog::Accepted) return;
    append_target_row(dlg.record());
    save_targets();
}

void target_panel::edit_target() {
    target_record cur;
    QPersistentModelIndex idx;
    if (!current_target(cur, &idx)) return;
    add_target_dialog dlg(this);
    dlg.setWindowTitle(tr("Edit Target"));
    dlg.set_record(cur);
    if (dlg.exec() != QDialog::Accepted) return;
    set_target_row(idx, dlg.record());
    save_targets();
}

void target_panel::import_properties() {
    target_record cur;
    QPersistentModelIndex idx;
    if (!current_target(cur, &idx)) {
        QMessageBox::information(this, tr("Import Properties"), tr("Select a target first - import overwrites the settings of " "the selected target."));
        return;
    }

    const QString path = QFileDialog::getOpenFileName(this, tr("Import Properties"), QString(), tr("Target properties (*.xml);;All files (*.*)"));
    if (path.isEmpty()) return;

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, tr("Import Properties"), tr("Could not read %1").arg(path));
        return;
    }

    QString error;
    if (!target_properties_from_xml(f.readAll(), cur, &error)) {
        QMessageBox::warning(this, tr("Import Properties"), tr("%1 is not a valid properties file:\n%2").arg(path, error));
        return;
    }

    if (!idx.isValid()) return;
    set_target_row(idx, cur);
    save_targets();
}

void target_panel::export_properties() {
    target_record cur;
    if (!current_target(cur)) {
        QMessageBox::information(this, tr("Export Properties"), tr("Select a target first."));
        return;
    }

    QString path = QFileDialog::getSaveFileName(this, tr("Export Properties"), cur.name.isEmpty() ? QStringLiteral("target.xml") : cur.name + QStringLiteral(".xml"), tr("Target properties (*.xml);;All files (*.*)"));
    if (path.isEmpty()) return;
    if (!path.contains(QLatin1Char('.'))) path += QStringLiteral(".xml");

    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, tr("Export Properties"), tr("Could not write %1").arg(path));
        return;
    }
    f.write(target_properties_to_xml(cur));
}

void target_panel::edit_properties() {
    target_record cur;
    QPersistentModelIndex idx;
    if (!current_target(cur, &idx)) return;
    auto* dlg = new target_properties_dialog(cur, this);
    connect(dlg, &target_properties_dialog::applied, this, [this, idx](const target_record& r) {
        if (!idx.isValid()) return;   // row removed while the dialog was open
        set_target_row(idx, r);
        save_targets();
    });
    connect(dlg, &target_properties_dialog::xmb_apply_requested, this, &target_panel::xmb_apply_requested);
    connect(dlg, &target_properties_dialog::xmb_refresh_requested, this, &target_panel::xmb_refresh_requested);
    dlg->show();
    dlg->raise();
    dlg->activateWindow();
}

void target_panel::resolve_mac_for_current() {
    target_record cur;
    QPersistentModelIndex idx;
    if (!current_target(cur, &idx)) return;

    const auto mac = opentm::tm_core::arp_lookup(cur.host);
    if (!mac) {
        QMessageBox::information(this, tr("Resolve MAC"), tr("No ARP entry for %1.\n\n""The host only caches addresses it has recently talked to on the ""same subnet - connect to the target first, and note that ARP ""does not cross a router.").arg(cur.host));
        return;
    }

    cur.mac = QString::fromStdString(opentm::tm_core::format_mac(*mac));
    set_target_row(idx, cur);
    save_targets();
    emit selection_changed();
    emit log_message(tr("    -- ARP: %1 is at %2").arg(cur.host, cur.mac));
}

void target_panel::set_reset_mode_for_current(int mode) {
    target_record cur;
    QPersistentModelIndex idx;
    if (!current_target(cur, &idx)) return;
    cur.reset_mode = mode;
    set_target_row(idx, cur);
    save_targets();
}

void target_panel::set_reset_kind_for_current(int kind) {
    target_record cur;
    QPersistentModelIndex idx;
    if (!current_target(cur, &idx)) return;
    cur.reset_kind = kind;
    set_target_row(idx, cur);
    save_targets();
}

void target_panel::remove_target() {
    target_record cur;
    QPersistentModelIndex idx;
    if (!current_target(cur, &idx)) return;
    auto* parent_item = model_->itemFromIndex(idx.parent());
    if (!parent_item) return;
    parent_item->removeRow(idx.row());
    if (parent_item->rowCount() == 0
        && parent_item != model_->invisibleRootItem()) {
        model_->invisibleRootItem()->removeRow(parent_item->row());
    }
    save_targets();
    emit target_removed(cur.id);
    emit selection_changed();
}

void target_panel::on_tree_selection_changed() {
    emit selection_changed();
}

void target_panel::on_tree_double_clicked(const QModelIndex& idx) {
    if (!idx.isValid()) return;
    const auto name_idx = idx.sibling(idx.row(), col_name);
    auto* it = model_->itemFromIndex(name_idx);
    if (!it) return;
    const int kind = it->data(kind_role).toInt();
    if (kind == kind_search) {
        emit search_requested();
        return;
    }
    if (kind == kind_target) {
        edit_target();
        return;
    }
    if (kind == kind_property) {
        const auto key = it->data(prop_key_role).toString();
        if (key != QStringLiteral("app_home/")
            && key != QStringLiteral("home dir"))
        {
            return;
        }
        const auto parent_idx = name_idx.parent();
        if (!parent_idx.isValid()) return;
        auto* target_item = model_->itemFromIndex(parent_idx);
        if (!target_item || target_item->data(kind_role).toInt() != kind_target) return;
        auto r = from_variant(target_item->data(record_role));
        const auto seed = (key == QStringLiteral("app_home/")) ? r.file_server_dir : r.home_dir;
        const auto picked = QFileDialog::getExistingDirectory(this, tr("Select %1 for %2").arg(key, r.name), seed);
        if (picked.isEmpty()) return;
        if (key == QStringLiteral("app_home/")) {
            r.file_server_dir = picked;
        } else {
            r.home_dir = picked;
        }
        target_item->setData(to_variant(r), record_role);
        set_property_for(QPersistentModelIndex(parent_idx), key, picked);
        save_targets();
        emit selection_changed();
    }
}

void target_panel::on_tree_context_menu(const QPoint& pos) {
    const auto idx = tree_->indexAt(pos);
    const auto global_pos = tree_->viewport()->mapToGlobal(pos);
    bool has_target = false;

    if (idx.isValid()) {
        auto* it = model_->itemFromIndex(idx.sibling(idx.row(), col_name));
        if (it) {
            const int kind = it->data(kind_role).toInt();
            if (kind == kind_target) {
                has_target = true;
                tree_->selectionModel()->setCurrentIndex(idx, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
            } else if (kind == kind_property) {
                const auto parent = idx.parent();
                if (parent.isValid()) {
                    tree_->selectionModel()->setCurrentIndex(parent, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
                    has_target = true;
                }
            }
        }
    }
    emit context_menu_requested(global_pos, has_target);
}

QStandardItem* target_panel::find_or_create_group(target_type t) {
    auto* root = model_->invisibleRootItem();
    for (int i = 0; i < root->rowCount(); ++i) {
        auto* g = root->child(i, col_name);
        if (g && g->data(kind_role).toInt() == kind_group
              && g->data(group_type_role).toInt() == static_cast<int>(t))
        {
            return g;
        }
    }
    auto* g = new QStandardItem(group_label(t));
    g->setData(static_cast<int>(t), group_type_role);
    g->setData(kind_group, kind_role);
    g->setEditable(false);
    g->setSelectable(false);
    QFont f = g->font();
    f.setBold(true);
    g->setFont(f);
    root->appendRow(spanned_row(g));
    tree_->setFirstColumnSpanned(g->row(), QModelIndex(), true);
    return g;
}

QPersistentModelIndex target_panel::append_target_row(const target_record& in) {
    target_record r = in;
    if (r.id.isEmpty()) r.id = new_target_id();
    auto* group = find_or_create_group(r.type);
    auto* name = new QStandardItem(r.name);
    name->setIcon(app_icon(QStringLiteral("target")));
    name->setData(to_variant(r), record_role);
    name->setData(kind_target, kind_role);
    auto* st   = new QStandardItem(tr("Disconnected"));
    for (auto* it : { name, st }) it->setEditable(false);
    group->appendRow({ name, st });
    populate_properties(name, r);
    tree_->expand(group->index());
    emit selection_changed();
    return QPersistentModelIndex(name->index());
}

void target_panel::set_target_row(const QPersistentModelIndex& idx, const target_record& in)
{
    if (!idx.isValid()) return;
    auto* parent_item = idx.parent().isValid() ? model_->itemFromIndex(idx.parent()) : model_->invisibleRootItem();
    if (!parent_item) return;
    const int row = idx.row();
    auto* name = parent_item->child(row, col_name);
    if (!name) return;
    // identity is never taken from the incoming record: an edit or an imported
    // properties file must not be able to re-point the row at another session
    target_record r = in;
    r.id = from_variant(name->data(record_role)).id;
    if (r.id.isEmpty()) r.id = new_target_id();
    name->setText(r.name);
    name->setData(to_variant(r), record_role);
    set_property_for(idx, QStringLiteral("address"), QString("%1:%2").arg(r.host).arg(r.port));
    set_property_for(idx, QStringLiteral("app_home/"), r.file_server_dir);
    set_property_for(idx, QStringLiteral("home dir"),  r.home_dir);

    // if the user changed the type, migrate the row to the matching group
    const auto parent_type = parent_item->data(group_type_role);
    if (parent_type.isValid() && parent_type.toInt() != static_cast<int>(r.type)) {
        auto taken = parent_item->takeRow(row);
        auto* new_group = find_or_create_group(r.type);
        new_group->appendRow(taken);
        tree_->expand(new_group->index());
        if (!taken.isEmpty() && taken.first()) {
            tree_->selectionModel()->setCurrentIndex(taken.first()->index(), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        }
        if (parent_item->rowCount() == 0
            && parent_item != model_->invisibleRootItem()) {
            model_->invisibleRootItem()->removeRow(parent_item->row());
        }
    }

    emit target_record_changed(r);
}

void target_panel::load_targets() {
    QSettings s;
    bool migrated = false;
    for (const auto& r : read_targets(s, &migrated)) append_target_row(r);
    if (migrated) save_targets();   // persist ids minted for pre-id targets
}

void target_panel::save_targets() const {
    QList<target_record> records;
    auto* root = model_->invisibleRootItem();
    for (int g = 0; g < root->rowCount(); ++g) {
        auto* group = root->child(g, col_name);
        if (!group) continue;
        if (group->data(kind_role).toInt() != kind_group) continue;
        for (int c = 0; c < group->rowCount(); ++c) {
            auto* name = group->child(c, col_name);
            if (!name) continue;
            if (name->data(kind_role).toInt() != kind_target) continue;
            const auto v = name->data(record_role);
            if (v.isValid()) records << from_variant(v);
        }
    }
    QSettings s;
    write_targets(s, records);
}

} // namespace opentm::tm_ui
