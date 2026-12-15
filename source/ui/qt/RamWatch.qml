// RAM Watch, as Chimera's: its menus (File, Edit, Watches, Settings, Columns), its
// toolbar, the count of watches over the list, the list with its columns,
// and the status line with the warning for addresses past their domain's
// end. New, Edit and Duplicate Watch share one editor window; RAM Poke,
// Edit Separator and Add Game Properties are windows of their own. Layout
// and bindings only, over the ramWatch view model.
import QtQuick
import QtQuick.Controls
import ChimeraDialogs
import QtQuick.Layouts

ApplicationWindow {
    id: win
    objectName: "ramWatchWindow"
    required property QtObject vm
    // the main window's: Paths folders, the clipboard, theme colours, a game core's properties, the hex editor
    property var folderOf: null
    property QtObject clipboard: null
    property var themeColor: (role, fallback) => fallback
    property QtObject customize: null
    property QtObject toolWindows: null
    property Window mainWindow: null
    property QtObject gameProperties: null
    property var viewInHexEditor: null
    title: qsTrId("ram_watch.ram_watch")
    width: 560
    height: 480
    minimumWidth: 400
    minimumHeight: 240

    WindowOptions { id: windowOptions; window: win; tool: "ramWatch"; vm: win.toolWindows; mainWindow: win.mainWindow }
    // Undo and Redo are this window's session's: closed, there is nothing to take back (issue 682)
    onVisibleChanged: if (visible) windowOptions.placeBack(false); else win.vm.run("forgetHistory")

    // Chimera asks before a list with changes is let go
    property var afterAsk: null
    property bool closingAsked: false
    function leaveList(then) {
        if (!win.vm.changed) { then(); return }
        win.afterAsk = then
        askSave.open()
    }
    // the program quitting asks the same question first (QuitQuestions.qml);
    // once every question is answered, the window closes with the program
    // without asking again. Closing the window asks when this is true too
    property bool quitting: false
    readonly property bool asksOnQuit: win.vm.changed
    readonly property string quitQuestion: askSave.text
    function askOnQuit(then) { win.leaveList(then) }
    MessageDialog {
        id: askSave
        objectName: "askSaveDialog"
        title: qsTrId("common.closing_with_unsaved_changes")
        text: qsTrId("ram_watch.save_watch_file")
        buttons: MessageDialog.Yes | MessageDialog.No | MessageDialog.Cancel
        onButtonClicked: (button) => {
            const then = win.afterAsk
            win.afterAsk = null
            if (button === MessageDialog.Cancel) return
            if (button === MessageDialog.Yes) {
                if (win.vm.path === "") { saveDialog.afterSave = then; win.openSave(); return }
                win.vm.run("save")
                // a save that failed goes no further: the window and the
                // changes stay, and the window's status line says why
                if (win.vm.changed) return
            }
            if (then) then()
        }
    }
    onClosing: (close) => {
        if (win.quitting) return
        if (win.closingAsked) { win.closingAsked = false; return }
        if (win.asksOnQuit) {
            close.accepted = false
            win.leaveList(() => {
                // No: the changes go with the window, so it opens again on the
                // list as it was saved (issue 509)
                if (win.vm.changed && win.vm.path !== "") win.vm.run("open", [win.vm.path, false])
                if (win.vm.changed) win.vm.run("newList")
                win.closingAsked = true
                win.close()
            })
        }
    }

    // the save dialog in Paths' Watch folder, made first: Tools, where it is by
    // default, may not be there yet, and the dialog went to the folder above (issue 522)
    function openSave() {
        if (win.folderOf) saveDialog.currentFolder = win.folderOf("Watch (.wch)", true)
        saveDialog.open()
    }
    FileDialog {
        id: openDialog
        title: qsTrId("ram_watch.open_a_watch_list")
        property bool append: false
        currentFolder: win.folderOf ? win.folderOf("Watch (.wch)") : ""
        nameFilters: [qsTrId("ram_watch.watch_files_wch"), qsTrId("common.all_files")]
        onAccepted: win.vm.run("open", [selectedFile, openDialog.append])
    }
    FileDialog {
        id: saveDialog
        title: qsTrId("ram_watch.save_the_watch_list_as")
        property var afterSave: null
        fileMode: FileDialog.SaveFile
        defaultSuffix: "wch"
        gameFileEnding: ".wch"
        currentFolder: win.folderOf ? win.folderOf("Watch (.wch)") : ""
        nameFilters: [qsTrId("ram_watch.watch_files_wch")]
        onAccepted: {
            win.vm.run("save", [selectedFile])
            const then = saveDialog.afterSave
            saveDialog.afterSave = null
            if (then && !win.vm.changed) then()
        }
        onRejected: saveDialog.afterSave = null
    }
    MessageDialog {
        id: notice
        buttons: MessageDialog.Ok
    }
    function tell(title, text) { notice.title = title; notice.text = text; notice.open() }
    MessageDialog {
        id: purgeAsk
        title: qsTrId("ram_watch.purge_duplicates")
        text: qsTrId("ram_watch.this_will_go_through_each_watch")
        buttons: MessageDialog.Ok | MessageDialog.Cancel
        onButtonClicked: (button) => { if (button === MessageDialog.Ok) win.vm.run("purgeDuplicates") }
    }

    // what the rows picked allow, as Chimera's menus ask it
    readonly property bool anyRow: win.vm.selectedCount > 0
    readonly property bool anyWatch: win.vm.selectedWatches > 0
    function editWatch(duplicate) {
        const info = JSON.parse(win.vm.run("editInfo", [duplicate ? "duplicate" : "edit"]))
        if (win.vm.selectedWatches === 0) {
            // separators picked: their text, as Chimera's Edit Separator asks it
            if (!duplicate && win.vm.selectedCount > 0) separatorPrompt.open()
            return
        }
        if (info.property) {
            win.tell(qsTrId("ram_watch.game_property"), qsTrId("ram_watch.a_game_property_s_watch_reads"))
            return
        }
        editor.start(duplicate ? "duplicate" : "edit", info)
    }
    function pokeWatch() {
        if (!win.anyWatch) return
        const info = JSON.parse(win.vm.run("pokeInfo"))
        if (info.mixed) { win.tell(qsTrId("ram_watch.unsupported_options"), qsTrId("ram_watch.ram_poke_does_not_support_mixed")); return }
        poke.start(info)
    }
    // On Double-Clicking a Watch, and Enter
    function openWatch() { if (win.vm.doubleClickToPoke) win.pokeWatch(); else win.editWatch(false) }
    function copyWatches() { const t = win.vm.run("copySelected"); if (t && win.clipboard) win.clipboard.setText(t) }
    function pasteWatches() { if (win.clipboard) win.vm.run("paste", [win.clipboard.text()]) }


    Action { id: newListAction; text: qsTrId("ram_watch.new_list"); icon.source: "qrc:/chimera/icons/NewFile.png"; shortcut: "Ctrl+N"; onTriggered: win.leaveList(() => win.vm.run("newList")) }
    Action { id: openAction; text: qsTrId("ram_watch.open_dialog"); icon.source: "qrc:/chimera/icons/OpenFile.png"; shortcut: "Ctrl+O"; onTriggered: win.leaveList(() => { openDialog.append = false; openDialog.open() }) }
    Action {
        id: saveAction; text: qsTrId("common.save"); icon.source: "qrc:/chimera/icons/SaveAs.png"; shortcut: "Ctrl+S"
        onTriggered: win.vm.path === "" ? win.openSave() : win.vm.run("save")
    }
    Action { id: newWatchAction; text: qsTrId("ram_watch.new_watch_mnemonic"); icon.source: "qrc:/chimera/icons/addWatch.ico"; shortcut: "Ctrl+W"; onTriggered: editor.start("new", JSON.parse(win.vm.run("editInfo", ["new"]))) }
    Action { id: editAction; text: qsTrId("ram_watch.edit_watch_mnemonic"); icon.source: "qrc:/chimera/icons/Cut.png"; shortcut: "Ctrl+E"; enabled: win.anyRow; onTriggered: win.editWatch(false) }
    Action { id: removeAction; text: qsTrId("ram_watch.remove_watch"); icon.source: "qrc:/chimera/icons/Delete.png"; shortcut: "Ctrl+R"; enabled: win.anyRow; onTriggered: win.vm.run("removeSelected") }
    Action { id: duplicateAction; text: qsTrId("ram_watch.duplicate_watch_mnemonic"); icon.source: "qrc:/chimera/icons/Duplicate.png"; shortcut: "Ctrl+D"; enabled: win.anyWatch; onTriggered: win.editWatch(true) }
    Action { id: splitAction; text: qsTrId("ram_watch.split_watch_mnemonic"); icon.source: "qrc:/chimera/icons/Split.png"; shortcut: "Ctrl+L"; enabled: win.vm.canSplit; onTriggered: win.vm.run("splitSelected") }
    Action { id: pokeAction; text: qsTrId("ram_watch.poke_address"); icon.source: "qrc:/chimera/icons/poke.png"; shortcut: "Ctrl+P"; enabled: win.vm.canPoke; onTriggered: win.pokeWatch() }
    // frozen addresses: written before every frame, for this session only
    Action { id: freezeAction; text: qsTrId("ram_watch.freeze_address"); icon.source: "qrc:/chimera/icons/Freeze.png"; shortcut: "Ctrl+F"; enabled: win.vm.canPoke || win.vm.selectionFrozen; onTriggered: win.vm.run("toggleFreeze") }
    Action { id: separatorAction; text: qsTrId("ram_watch.insert_separator"); icon.source: "qrc:/chimera/icons/InsertSeparator.png"; shortcut: "Ctrl+I"; onTriggered: win.vm.run("insertSeparator") }
    Action { id: clearCountsAction; text: qsTrId("ram_watch.clear_change_counts_mnemonic"); shortcut: "Alt+C"; onTriggered: win.vm.run("clearChangeCounts") }
    Action { id: upAction; text: qsTrId("ram_watch.move_up_mnemonic"); icon.source: "qrc:/chimera/icons/MoveUp.png"; shortcut: "Ctrl+Up"; enabled: win.anyRow; onTriggered: win.vm.run("moveSelected", ["up"]) }
    Action { id: downAction; text: qsTrId("ram_watch.move_down_mnemonic"); icon.source: "qrc:/chimera/icons/MoveDown.png"; shortcut: "Ctrl+Down"; enabled: win.anyRow; onTriggered: win.vm.run("moveSelected", ["down"]) }
    Action { id: topAction; text: qsTrId("ram_watch.move_top"); icon.source: "qrc:/chimera/icons/MoveTop.png"; shortcut: "Ctrl+Shift+Up"; enabled: win.anyRow; onTriggered: win.vm.run("moveSelected", ["top"]) }
    Action { id: bottomAction; text: qsTrId("ram_watch.move_bottom"); icon.source: "qrc:/chimera/icons/MoveBottom.png"; shortcut: "Ctrl+Shift+Down"; enabled: win.anyRow; onTriggered: win.vm.run("moveSelected", ["bottom"]) }
    Action { id: selectAllAction; text: qsTrId("common.select_all"); shortcut: "Ctrl+A"; onTriggered: win.vm.run("selectAll") }
    // Edit > Undo and Redo: the list's own changes, kept by the view model (issue 682)
    Action { id: undoAction; objectName: "ramWatchUndo"; text: qsTrId("ram_search.undo"); icon.source: "qrc:/chimera/icons/undo.png"; shortcut: "Ctrl+Z"; enabled: win.vm.canUndo; onTriggered: win.vm.run("undo") }
    Action { id: redoAction; objectName: "ramWatchRedo"; text: qsTrId("ram_search.redo_mnemonic"); icon.source: "qrc:/chimera/icons/redo.png"; shortcut: "Ctrl+Y"; enabled: win.vm.canRedo; onTriggered: win.vm.run("redo") }
    // Redo's other keys, as most programs have it
    Shortcut { sequences: ["Ctrl+Shift+Z"]; enabled: win.vm.canRedo; onActivated: win.vm.run("redo") }

    menuBar: MenuBar {
        Menu {
            title: qsTrId("ram_watch.files")
            delegate: ShortcutMenuEntry {}
            MenuEntry { action: newListAction }
            MenuEntry { action: openAction }
            MenuEntry { action: saveAction; enabled: win.vm.changed }
            Action { text: qsTrId("ram_watch.save_as"); shortcut: "Ctrl+Shift+S"; onTriggered: win.openSave() }
            Action { text: qsTrId("ram_watch.append_file"); onTriggered: { openDialog.append = true; openDialog.open() } }
            Menu {
                delegate: MenuEntry {}
                id: recentMenu
                title: qsTrId("common.recent")
                icon.source: "qrc:/chimera/icons/Recent.png"
                MenuEntry { text: qsTrId("common.none"); enabled: false; visible: win.vm.recentFiles === ""; height: visible ? implicitHeight : 0 }
                Instantiator {
                    model: win.vm.recentFiles === "" ? [] : win.vm.recentFiles.split("\n")
                    delegate: MenuEntry {
                        required property string modelData
                        text: modelData
                        onTriggered: win.leaveList(() => win.vm.run("open", [modelData, false]))
                    }
                    onObjectAdded: (index, object) => recentMenu.insertItem(index, object)
                    onObjectRemoved: (index, object) => recentMenu.removeItem(object)
                }
            }
            MenuDivider {}
            Action { property string keysShown: "Alt+F4"; text: qsTrId("common.close_mnemonic"); onTriggered: win.close() }
        }
        Menu {
            objectName: "ramWatchEditMenu"
            title: qsTrId("common.edit")
            delegate: ShortcutMenuEntry {}
            MenuEntry { action: undoAction }
            MenuEntry { action: redoAction }
            MenuDivider {}
            // the list's own keys do these (Ctrl+C and Ctrl+V reach it as text boxes have them)
            Action { property string keysShown: "Ctrl+C"; text: qsTrId("hex_editor.copy"); enabled: win.anyRow; onTriggered: win.copyWatches() }
            Action { property string keysShown: "Ctrl+V"; text: qsTrId("hex_editor.paste"); onTriggered: win.pasteWatches() }
            MenuDivider {}
            MenuEntry { action: selectAllAction }
        }
        Menu {
            title: qsTrId("ram_watch.watches")
            delegate: ShortcutMenuEntry {}
            Menu {
                delegate: MenuEntry {}
                id: domainMenu
                title: qsTrId("ram_watch.default_domain")
                Instantiator {
                    model: win.vm.domains === "" ? [] : win.vm.domains.split(",")
                    delegate: ChoiceEntry {
                        required property string modelData
                        text: modelData
                        value: modelData
                        chosen: win.vm.defaultDomain
                        onPicked: (v) => win.vm.defaultDomain = v
                    }
                    onObjectAdded: (index, object) => domainMenu.insertItem(index, object)
                    onObjectRemoved: (index, object) => domainMenu.removeItem(object)
                }
            }
            MenuDivider {}
            MenuEntry { action: newWatchAction }
            // only a game core has properties to offer
            MenuEntry {
                text: qsTrId("ram_watch.add_game_properties_dialog")
                visible: propertyPicker.names.length > 0; height: visible ? implicitHeight : 0
                onTriggered: propertyPicker.open()
            }
            MenuEntry { action: editAction }
            MenuEntry { action: removeAction }
            MenuEntry { action: duplicateAction }
            MenuEntry { action: splitAction }
            MenuEntry { action: pokeAction }
            MenuEntry { action: freezeAction }
            MenuEntry { action: separatorAction }
            MenuEntry { action: clearCountsAction }
            MenuEntry { text: qsTrId("ram_watch.purge_duplicate_watches"); onTriggered: purgeAsk.open() }
            MenuDivider {}
            MenuEntry { action: upAction }
            MenuEntry { action: downAction }
            MenuEntry { action: topAction }
            MenuEntry { action: bottomAction }
        }
        Menu {
            delegate: MenuEntry {}
            title: qsTrId("common.settings")
            Menu {
                delegate: MenuEntry {}
                title: qsTrId("ram_watch.define_previous_value")
                ChoiceEntry { text: qsTrId("ram_watch.previous_frame"); value: 2; chosen: win.vm.previousType; onPicked: (v) => win.vm.previousType = v }
                ChoiceEntry { text: qsTrId("ram_watch.last_change"); value: 3; chosen: win.vm.previousType; onPicked: (v) => win.vm.previousType = v }
                ChoiceEntry { text: qsTrId("ram_watch.original"); value: 0; chosen: win.vm.previousType; onPicked: (v) => win.vm.previousType = v }
            }
            MenuEntry { text: qsTrId("ram_watch.display_watches_on_screen"); checkable: true; checked: win.vm.showOnScreen; onTriggered: win.vm.showOnScreen = checked }
            Menu {
                delegate: MenuEntry {}
                title: qsTrId("ram_watch.on_double_clicking_a_watch")
                ChoiceEntry { text: qsTrId("ram_watch.edit_watch"); value: false; chosen: win.vm.doubleClickToPoke; onPicked: (v) => win.vm.doubleClickToPoke = v }
                ChoiceEntry { text: qsTrId("ram_watch.poke_address"); value: true; chosen: win.vm.doubleClickToPoke; onPicked: (v) => win.vm.doubleClickToPoke = v }
            }
            MenuDivider {}
            MenuEntry { text: qsTrId("common.save_window_position"); checkable: true; checked: windowOptions.savePosition; onTriggered: windowOptions.set("save", checked) }
            MenuEntry {
                text: qsTrId("common.stay_on_top"); checkable: true; checked: windowOptions.onTop
                visible: windowOptions.canStayOnTop; height: visible ? implicitHeight : 0
                onTriggered: windowOptions.set("top", checked)
            }
            MenuEntry { text: qsTrId("common.float_from_main_window"); checkable: true; checked: windowOptions.floating; onTriggered: windowOptions.set("float", checked) }
            MenuEntry {
                text: qsTrId("common.restore_defaults_mnemonic")
                // RAM Watch's own: its columns as at first, watches shown on screen, a double click pokes
                onTriggered: {
                    win.vm.hiddenColumns = "Prev,Diff,Type"
                    win.vm.showOnScreen = true
                    win.vm.doubleClickToPoke = true
                    windowOptions.restore()
                }
            }
        }
        Menu {
            delegate: MenuEntry {}
            id: columnsMenu
            title: qsTrId("ram_watch.columns")
            Instantiator {
                model: win.columns
                delegate: MenuEntry {
                    required property var modelData
                    text: modelData.text + " (" + modelData.name + "Column)"
                    checkable: true
                    checked: win.shown(modelData.key)
                    onTriggered: win.showColumn(modelData.key, checked)
                }
                onObjectAdded: (index, object) => columnsMenu.insertItem(index, object)
                onObjectRemoved: (index, object) => columnsMenu.removeItem(object)
            }
        }
    }

    // Chimera's columns: its key (the view model's sort name), heading, width and the row model's field
    readonly property var columns: [
        {key: "OSD", name: "OnScreen", text: "OSD", width: 34, field: "onScreen"},
        {key: "Address", name: "Address", text: qsTrId("ram_columns.address"), width: 78, field: "address"},
        {key: "Value", name: "Value", text: qsTrId("ram_columns.value"), width: 77, field: "value"},
        {key: "Prev", name: "Prev", text: qsTrId("ram_columns.prev"), width: 77, field: "previous"},
        {key: "Changes", name: "Changes", text: qsTrId("ram_columns.changes"), width: 78, field: "changes"},
        {key: "Diff", name: "Diff", text: qsTrId("ram_columns.diff"), width: 77, field: "diff"},
        {key: "Type", name: "Type", text: qsTrId("ram_columns.type"), width: 72, field: "type"},
        {key: "Domain", name: "Domain", text: qsTrId("ram_columns.domain"), width: 72, field: "domain"},
        {key: "Notes", name: "Notes", text: qsTrId("ram_columns.notes"), width: 166, field: "note"}
    ]
    readonly property var hidden: win.vm.hiddenColumns === "" ? [] : win.vm.hiddenColumns.split(",")
    function shown(key) { return win.hidden.indexOf(key) < 0 }
    function showColumn(key, on) {
        const now = win.hidden.filter((k) => k !== key)
        if (!on) now.push(key)
        win.vm.hiddenColumns = now.join(",")
    }
    // the widths a person dragged the columns to, by key, remembered when let go (issue 523)
    property var widths: ({})
    Component.onCompleted: {
        const o = {}
        for (const p of win.vm.columnWidths.split(",")) {
            const at = p.lastIndexOf(":")
            if (at > 0 && parseInt(p.substring(at + 1)) > 0) o[p.substring(0, at)] = parseInt(p.substring(at + 1))
        }
        win.widths = o
    }
    function resizeColumn(key, width, done) {
        const o = Object.assign({}, win.widths)
        o[key] = Math.round(width)
        win.widths = o
        if (done) win.vm.columnWidths = Object.keys(o).map((k) => k + ":" + o[k]).join(",")
    }
    readonly property var visibleColumns: win.columns.filter((c) => win.shown(c.key)).map((c) => win.widths[c.key] ? Object.assign({}, c, {width: win.widths[c.key]}) : c)
    // the headings' model: changed only when a column is shown or hidden, so a heading being dragged stays
    readonly property var visibleKeys: win.columns.filter((c) => win.shown(c.key)).map((c) => c.key)
    // the grid, as Chimera's list draws it, in the theme's colour: a line at the left of every column but the first
    readonly property color gridColour: win.themeColor("GridLines", String(Qt.darker(palette.base, 1.25)))
    // how wide the columns are together: wider than the list, the list scrolls sideways (issue 796)
    readonly property real columnsWidth: win.visibleColumns.reduce((sum, c) => sum + c.width, 0)
    readonly property var columnLines: {
        const at = []
        let x = 0
        for (let i = 0; i + 1 < win.visibleColumns.length; i++) { x += win.visibleColumns[i].width; at.push(x) }
        return at
    }

    header: ToolBar {
        RowLayout {
            spacing: 0
            component Tool: ToolButton {
                property string tip: action ? action.text.replace("&", "") : ""
                display: AbstractButton.IconOnly
                ToolTip.visible: hovered
                ToolTip.text: tip
                ToolTip.delay: 500
            }
            Tool { action: newListAction; tip: qsTrId("ram_watch.new") }
            Tool { action: openAction; tip: qsTrId("ram_watch.open") }
            Tool { action: saveAction; tip: qsTrId("ram_watch.save") }
            ToolSeparator {}
            Tool { action: newWatchAction; tip: qsTrId("ram_watch.new_watch") }
            Tool { action: editAction; tip: qsTrId("ram_watch.edit_watch") }
            Tool { action: removeAction; tip: qsTrId("common.cut") }
            // Chimera's own "C" button
            ToolButton {
                text: qsTrId("ram_watch.c"); onClicked: win.vm.run("clearChangeCounts")
                ToolTip.visible: hovered; ToolTip.text: qsTrId("ram_watch.clear_change_counts"); ToolTip.delay: 500
            }
            Tool { action: duplicateAction; tip: qsTrId("ram_watch.duplicate_watch") }
            Tool { action: splitAction; tip: qsTrId("ram_watch.split_watch") }
            Tool { action: pokeAction }
            Tool { action: freezeAction }
            Tool { action: separatorAction; tip: qsTrId("ram_watch.separator") }
            ToolSeparator {}
            Tool { action: upAction; tip: qsTrId("ram_watch.move_up") }
            Tool { action: downAction; tip: qsTrId("ram_watch.move_down") }
        }
    }

    footer: RowLayout {
        spacing: 4
        ToolButton {
            objectName: "ramWatchInvalid"
            visible: win.vm.invalidCount > 0
            icon.source: "qrc:/chimera/icons/ExclamationRed.png"
            display: AbstractButton.IconOnly
            ToolTip.visible: hovered
            ToolTip.text: qsTrId("ram_watch.warning_out_of_range_addresses_in")
            onClicked: win.vm.run("removeInvalid")
        }
        Label {
            Layout.fillWidth: true
            padding: 4
            text: win.vm.error !== "" ? win.vm.error : win.vm.status
            elide: Text.ElideRight
        }
    }

    // the list's right-click menu
    Menu {
        id: listMenu
        delegate: ShortcutMenuEntry {}
        MenuEntry { action: newWatchAction; visible: !win.anyRow; height: visible ? implicitHeight : 0 }
        Action { property string keysShown: "Ctrl+E"; text: qsTrId("common.edit"); icon.source: "qrc:/chimera/icons/Cut.png"; enabled: win.anyRow; onTriggered: win.editWatch(false) }
        Action { property string keysShown: "Ctrl+R"; text: qsTrId("common.remove_mnemonic"); icon.source: "qrc:/chimera/icons/Delete.png"; enabled: win.anyRow; onTriggered: win.vm.run("removeSelected") }
        Action { property string keysShown: "Ctrl+D"; text: qsTrId("ram_watch.duplicate"); icon.source: "qrc:/chimera/icons/Duplicate.png"; enabled: win.anyWatch; onTriggered: win.editWatch(true) }
        Action { property string keysShown: "Ctrl+L"; text: qsTrId("ram_watch.split"); icon.source: "qrc:/chimera/icons/Split.png"; enabled: win.vm.canSplit; onTriggered: win.vm.run("splitSelected") }
        Action { property string keysShown: "Ctrl+P"; text: qsTrId("ram_watch.poke"); icon.source: "qrc:/chimera/icons/poke.png"; enabled: win.vm.canPoke; onTriggered: win.pokeWatch() }
        MenuEntry {
            action: Action {
                property string keysShown: "Ctrl+F"
                text: win.vm.selectionFrozen ? qsTrId("ram_watch.unfreeze_address") : qsTrId("common.freeze_address")
                icon.source: win.vm.selectionFrozen ? "qrc:/chimera/icons/Unfreeze.png" : "qrc:/chimera/icons/Freeze.png"
                onTriggered: win.vm.run("toggleFreeze")
            }
            visible: win.vm.canPoke || win.vm.selectionFrozen; height: visible ? implicitHeight : 0
        }
        MenuEntry {
            text: qsTrId("ram_watch.unfreeze_all"); icon.source: "qrc:/chimera/icons/Unfreeze.png"
            visible: win.vm.anyFrozen; height: visible ? implicitHeight : 0
            onTriggered: win.vm.run("unfreezeAll")
        }
        MenuEntry {
            text: qsTrId("ram_watch.view_in_hex_editor")
            visible: win.vm.selectedWatches === 1 && win.viewInHexEditor !== null; height: visible ? implicitHeight : 0
            onTriggered: {
                const info = JSON.parse(win.vm.run("editInfo", ["edit"]))
                win.viewInHexEditor(info.domain, parseInt(info.address, 16))
            }
        }
        MenuDivider {}
        Action { property string keysShown: "Ctrl+I"; text: qsTrId("ram_watch.insert_separator_mnemonic"); icon.source: "qrc:/chimera/icons/InsertSeparator.png"; onTriggered: win.vm.run("insertSeparator") }
        Action { property string keysShown: "Ctrl+Up"; text: qsTrId("ram_watch.move_up_mnemonic"); icon.source: "qrc:/chimera/icons/MoveUp.png"; enabled: win.anyRow; onTriggered: win.vm.run("moveSelected", ["up"]) }
        Action { property string keysShown: "Ctrl+Down"; text: qsTrId("ram_watch.move_down_mnemonic"); icon.source: "qrc:/chimera/icons/MoveDown.png"; enabled: win.anyRow; onTriggered: win.vm.run("moveSelected", ["down"]) }
        MenuEntry { action: topAction }
        MenuEntry { action: bottomAction }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        Label { objectName: "ramWatchCount"; text: win.vm.countText; padding: 4 }
        // the headings: a click sorts by the column, again the other way round; they move
        // sideways with the rows (issue 796)
        Item {
            Layout.fillWidth: true
            implicitHeight: watchHeadings.implicitHeight
            clip: true
            Row {
                id: watchHeadings
                objectName: "ramWatchHeadings"
                x: -list.contentX
                Repeater {
                    model: win.visibleKeys
                    delegate: ColumnHeading {
                        required property string modelData
                        required property int index
                        readonly property var column: win.visibleColumns[index] || {text: "", width: 0}
                        text: column.text
                        width: index === win.visibleKeys.length - 1 ? Math.max(column.width, list.width - x) : column.width
                        textColour: win.themeColor("HeaderText", String(palette.buttonText))
                        fill: win.themeColor("HeaderBackground", String(palette.window))
                        onClicked: win.vm.run("sort", [modelData])
                        onResizing: (w) => win.resizeColumn(modelData, w, false)
                        onResized: (w) => win.resizeColumn(modelData, w, true)
                    }
                }
            }
        }
        ListView {
            boundsBehavior: Flickable.StopAtBounds
            id: list
            objectName: "ramWatchList"
            // what its rows lie on, drawn under its scroll bars: rows pass under the bar along the bottom (issue 826)
            readonly property color underBars: win.color
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            focus: true
            model: win.vm.rows("watches")
            ScrollBar.vertical: ScrollBar { id: watchBar }
            // the rows end where the scroll bar begins while it is shown, not under it (issue 724)
            readonly property real rowWidth: width - (watchBar.visible ? watchBar.width : 0)
            // columns wider than the list: a scroll bar along the bottom, and the rows as wide as the
            // columns; the last row scrolls above that bar, and the last column out from under the bar
            // down the side (issue 796). How far it scrolls, and whether that bar is there, go by the
            // list's width less the side bar's width, whether that bar shows or not: going by whether it
            // shows, which hangs on the scrolling room, was a binding loop
            contentWidth: Math.max(win.columnsWidth, width - watchBar.width)
            flickableDirection: Flickable.AutoFlickIfNeeded
            ScrollBar.horizontal: ScrollBar { id: watchAcross; objectName: "ramWatchAcross"; policy: win.columnsWidth > list.width - watchBar.width + 0.5 ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff }
            bottomMargin: watchAcross.visible ? watchAcross.height : 0
            rightMargin: watchBar.width
            Keys.onPressed: (event) => {
                if (event.key === Qt.Key_Delete) { win.vm.run("removeSelected"); event.accepted = true }
                else if (event.matches(StandardKey.Copy)) { win.copyWatches(); event.accepted = true }
                else if (event.matches(StandardKey.Paste)) { win.pasteWatches(); event.accepted = true }
                else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) { win.openWatch(); event.accepted = true }
            }
            delegate: Rectangle {
                id: row
                required property int index
                required property var model
                readonly property bool separator: row.model.separator === true
                width: Math.max(win.columnsWidth, list.rowWidth)
                height: 22
                color: row.model.selected ? palette.highlight
                     : row.separator ? palette.window
                     : row.model.invalid ? win.themeColor("RowInvalid", "#FFDAB9")
                     : row.model.frozen ? win.themeColor("RowActive", "#E0FFFF")
                     : win.themeColor("RowDefault", palette.base)
                // the grid, as Chimera's list draws it: a line under every row and between the columns; a
                // separator spans the row, its text over the columns, with no lines through it (issue 690)
                Repeater {
                    model: row.separator ? [] : win.columnLines
                    delegate: Rectangle { objectName: "columnLine"; required property real modelData; x: modelData; width: 1; height: row.height; color: win.gridColour }
                }
                Rectangle { y: row.height - 1; width: row.width; height: 1; color: win.gridColour }
                Row {
                    anchors.fill: parent
                    visible: !row.separator
                    Repeater {
                        model: win.visibleColumns
                        delegate: Item {
                            required property var modelData
                            required property int index
                            width: index === win.visibleColumns.length - 1 ? Math.max(modelData.width, Math.max(win.columnsWidth, list.rowWidth) - x) : modelData.width
                            height: row.height
                            CheckBox {
                                visible: modelData.key === "OSD"
                                anchors.centerIn: parent
                                checked: row.model.onScreen === true
                                padding: 0
                                onClicked: win.vm.run("setOnScreen", [row.index, checked])
                            }
                            Label {
                                visible: modelData.key !== "OSD"
                                anchors.fill: parent
                                leftPadding: 3
                                verticalAlignment: Text.AlignVCenter
                                text: { const v = row.model[modelData.field]; return v === undefined || v === null ? "" : String(v) }
                                font.family: modelData.key === "Notes" || modelData.key === "Domain" ? Qt.application.font.family : "monospace"
                                elide: Text.ElideRight
                                color: row.model.selected ? palette.highlightedText : palette.text
                            }
                        }
                    }
                }
                // a separator's text, in the Address column and past it
                Label {
                    visible: row.separator
                    x: 3
                    anchors.verticalCenter: parent.verticalCenter
                    text: row.model.note
                    font.bold: true
                    color: row.model.selected ? palette.highlightedText : palette.text
                }
            }
            // presses, drags and double clicks over the rows (issue 554)
            ListRowsMouse {
                list: list
                anchors.leftMargin: win.shown("OSD") ? Math.max(0, 34 - list.contentX) : 0   // the OSD box takes its own clicks
                isPicked: (r) => { const item = list.itemAtIndex(r); return item !== null && item.model.selected === true }
                onPick: (row, mode) => win.vm.run("select", [row, mode])
                onMenu: listMenu.popup()
                onActivated: win.openWatch()
            }
        }
    }

    // New Watch, Edit Watch(es), Duplicate Watch: Chimera's one editor
    ApplicationWindow {
        id: editor
        objectName: "watchEditorWindow"
        property string mode: "new"
        property var info: ({})
        property var displays: []
        title: editor.mode === "new" ? qsTrId("ram_watch.new_watch") : editor.mode === "duplicate" ? qsTrId("ram_watch.duplicate_watch")
             : editor.info.many ? qsTrId("ram_watch.edit_watches") : qsTrId("ram_watch.edit_watch")
        width: 300
        height: 260
        modality: Qt.platform.os === "osx" ? Qt.WindowModal : Qt.ApplicationModal // a sheet on a Mac, which keeps an application-modal window over other apps (#541)
        function start(mode, info) {
            editor.mode = mode
            editor.info = info
            domainBox.model = win.vm.domains === "" ? [] : win.vm.domains.split(",")
            domainBox.currentIndex = Math.max(0, domainBox.model.indexOf(info.domain))
            addressBox.text = info.address
            sizeBox.currentIndex = [1, 2, 4, 8].indexOf(info.size)
            editor.fillDisplays(info.display)
            bigEndianBox.checkState = info.bigEndian === 2 ? Qt.PartiallyChecked : info.bigEndian === 1 ? Qt.Checked : Qt.Unchecked
            notesBox.text = info.note
            editor.show()
            editor.raise()
            notesBox.forceActiveFocus()
        }
        function fillDisplays(keep) {
            editor.displays = JSON.parse(win.vm.run("displays", [[1, 2, 4, 8][sizeBox.currentIndex]]))
            displayBox.model = editor.displays.map((d) => d.name)
            const at = editor.displays.findIndex((d) => d.display === keep)
            displayBox.currentIndex = at >= 0 ? at : 0
        }
        function accept() {
            const size = [1, 2, 4, 8][sizeBox.currentIndex]
            const display = editor.displays[displayBox.currentIndex].display
            const endian = bigEndianBox.checkState === Qt.PartiallyChecked ? 2 : bigEndianBox.checked ? 1 : 0
            const ok = editor.mode === "new"
                ? win.vm.run("newWatch", [domainBox.currentText, addressBox.text, size, display, endian === 1, notesBox.text])
                : win.vm.run(editor.mode === "duplicate" ? "duplicateSelected" : "editSelected", [size, display, endian, editor.info.many ? "" : addressBox.text, notesBox.text])
            if (win.vm.error === "") editor.close()
        }
        GridLayout {
            anchors.fill: parent
            anchors.margins: 10
            columns: 2
            Label { text: qsTrId("ram_watch.mem_domain"); Layout.alignment: Qt.AlignRight }
            ComboBox { id: domainBox; Layout.fillWidth: true; enabled: editor.mode === "new" }
            Label { text: qsTrId("ram_watch.address"); Layout.alignment: Qt.AlignRight }
            RowLayout {
                Label { text: "0x" }
                TextField { id: addressBox; Layout.fillWidth: true; font.family: "monospace"; enabled: !editor.info.many }
            }
            Label { text: qsTrId("ram_watch.size"); Layout.alignment: Qt.AlignRight }
            ComboBox {
                id: sizeBox
                Layout.fillWidth: true
                model: [qsTrId("common.1_byte"), qsTrId("common.2_byte"), qsTrId("common.4_byte"), qsTrId("common.8_byte")]
                onActivated: editor.fillDisplays(editor.displays.length > 0 ? editor.displays[displayBox.currentIndex].display : 0)
            }
            Item { width: 1 }
            CheckBox { id: bigEndianBox; text: qsTrId("ram_watch.big_endian"); tristate: editor.info.many === true }
            Label { text: qsTrId("ram_watch.display_type"); Layout.alignment: Qt.AlignRight }
            ComboBox { id: displayBox; Layout.fillWidth: true; enabled: !(editor.info.sizesDiffer === true) }
            Label { text: qsTrId("ram_watch.notes"); Layout.alignment: Qt.AlignRight }
            TextField { id: notesBox; Layout.fillWidth: true; enabled: !editor.info.many; maximumLength: 256; onAccepted: editor.accept() }
            Label { Layout.columnSpan: 2; text: win.vm.error; color: win.themeColor("AccentError", "#b00020"); visible: text !== ""; wrapMode: Text.Wrap; Layout.fillWidth: true }
            RowLayout {
                Layout.columnSpan: 2
                Layout.alignment: Qt.AlignRight
                Button { text: qsTrId("common.ok"); highlighted: true; onClicked: editor.accept() }
                Button { text: qsTrId("common.cancel"); onClicked: editor.close() }
            }
        }
    }

    // RAM Poke: a value written into the watches picked
    RamPoke { id: poke; vm: win.vm; tell: win.tell }

    // Edit Separator: the text of the separators picked
    ApplicationWindow {
        id: separatorPrompt
        title: qsTrId("ram_watch.edit_separator")
        width: 300
        height: 120
        modality: Qt.platform.os === "osx" ? Qt.WindowModal : Qt.ApplicationModal // a sheet on a Mac, which keeps an application-modal window over other apps (#541)
        objectName: "separatorPrompt"
        // starts from the separator's text, to be changed rather than typed again (issue 690)
        function open() {
            separatorText.text = win.vm.run("separatorText") || ""
            separatorPrompt.show(); separatorPrompt.raise(); separatorText.forceActiveFocus(); separatorText.selectAll()
        }
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 10
            Label { text: qsTrId("ram_watch.separator_text") }
            TextField { id: separatorText; objectName: "separatorText"; Layout.fillWidth: true; onAccepted: okSeparator.clicked() }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Button { id: okSeparator; text: qsTrId("common.ok"); onClicked: { win.vm.run("editSeparators", [separatorText.text]); separatorPrompt.close() } }
                Button { text: qsTrId("common.cancel"); onClicked: separatorPrompt.close() }
            }
        }
    }

    // Add Game Properties: a game core's properties, each ticked to be watched
    ApplicationWindow {
        id: propertyPicker
        title: qsTrId("ram_watch.add_game_properties")
        width: 320
        height: 400
        modality: Qt.platform.os === "osx" ? Qt.WindowModal : Qt.ApplicationModal // a sheet on a Mac, which keeps an application-modal window over other apps (#541)
        property var names: []
        property var ticked: ({})
        Connections {
            target: win.vm
            function onDomainsChanged() { propertyPicker.names = win.gameProperties ? (win.gameProperties.run("list") || "").split("\n").filter((n) => n !== "") : [] }
        }
        Component.onCompleted: propertyPicker.names = win.gameProperties ? (win.gameProperties.run("list") || "").split("\n").filter((n) => n !== "") : []
        function open() { propertyPicker.ticked = ({}); propertyPicker.show(); propertyPicker.raise() }
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 10
            ListView {
                boundsBehavior: Flickable.StopAtBounds
                id: pickList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: propertyPicker.names
                ScrollBar.vertical: ScrollBar {}
                delegate: CheckBox {
                    required property string modelData
                    text: modelData
                    onToggled: { const t = propertyPicker.ticked; t[modelData] = checked; propertyPicker.ticked = t }
                }
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Button {
                    text: qsTrId("common.ok")
                    onClicked: {
                        for (const n of propertyPicker.names) if (propertyPicker.ticked[n]) win.vm.run("addProperty", [n])
                        propertyPicker.close()
                    }
                }
                Button { text: qsTrId("common.cancel"); onClicked: propertyPicker.close() }
            }
        }
    }
    // a .wch file dropped on the window opens as File > Open opens it: after
    // asking about unsaved changes, and replacing the list. The first one of
    // several is opened; other files are left alone (issue 623)
    DropArea {
        objectName: "watchDrop"
        anchors.fill: parent
        onEntered: (drag) => { drag.accepted = drag.hasUrls }
        onDropped: (drop) => {
            if (!drop.hasUrls) return
            for (const url of drop.urls) {
                if (!url.toString().toLowerCase().endsWith(".wch")) continue
                win.leaveList(() => win.vm.run("open", [url, false]))
                break
            }
            drop.accept()
        }
    }
}
