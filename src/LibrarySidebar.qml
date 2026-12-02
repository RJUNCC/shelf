import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The library, as a panel beside every tab: the books (searched, and
// filtered by shelf or collection), the workspaces, and the study tools.
// It folds away with Ctrl+B or the button at the start of the tab strip.
Rectangle {
    id: sidebar
    color: "#131316"
    implicitWidth: 270

    readonly property bool typing: bookSearch.activeFocus || collectionDialog.visible || removeDialog.visible
    readonly property string openBookId: win.currentTab > 0 && win.currentTab <= tabs.count ? tabs.get(win.currentTab - 1).bookId : ""
    // The shelves list folds away to give the books more room.
    property bool shelvesOpen: library.setting("sidebar:shelves", true)
    function toggleShelves() {
        shelvesOpen = !shelvesOpen
        library.setSetting("sidebar:shelves", shelvesOpen)
    }
    readonly property string shelfLabel: {
        const item = win.shelfItems().find(s => s.key === library.shelf)
        return item ? item.label : qsTr("All books")
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 4
            Label {
                text: "Shelf"
                font.pixelSize: 20
                font.weight: Font.DemiBold
                Layout.fillWidth: true
            }
            ToolButton {
                id: addButton
                implicitWidth: 34
                implicitHeight: 34
                icon.source: "image://icon/plus?color=" + encodeURIComponent(theme.accent)
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Add books or a web article")
                onClicked: addMenu.popup(addButton, 0, addButton.height)
                Menu {
                    id: addMenu
                    Material.roundedScale: theme.radius
                    MenuItem { text: qsTr("Add books… (Ctrl+O)"); onTriggered: library.pickFiles() }
                    MenuItem { text: qsTr("Save a web article… (Ctrl+Shift+O)"); onTriggered: win.saveArticle("") }
                }
            }
        }

        CompactField {
            id: bookSearch
            Layout.fillWidth: true
            hint: qsTr("Search title or author")
            text: library.search
            onTextChanged: if (text !== library.search) library.search = text
            Keys.onEscapePressed: { text = ""; focus = false }
        }

        // The shelves and collections, with their counts: a click shows one,
        // books dragged onto a collection join it, a right-click renames or
        // deletes it.
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 4
            spacing: 0
            Label {
                Layout.fillWidth: true
                text: sidebar.shelvesOpen ? qsTr("Shelves") : qsTr("Shelves · %1").arg(sidebar.shelfLabel)
                elide: Text.ElideRight
                font.pixelSize: 12
                font.weight: Font.DemiBold
                font.capitalization: Font.AllUppercase
                opacity: 0.55
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: sidebar.toggleShelves()
                }
            }
            ToolButton {
                text: "+"
                font.pixelSize: 18
                implicitWidth: 30
                implicitHeight: 30
                ToolTip.visible: hovered
                ToolTip.text: qsTr("New collection (Ctrl+N)")
                onClicked: { collectionDialog.forBook = ""; collectionDialog.open() }
            }
            ToolButton {
                text: "⋯"
                implicitWidth: 30
                implicitHeight: 30
                onClicked: filterMenu.popup()
            }
            ToolButton {
                text: sidebar.shelvesOpen ? "▾" : "▸"
                implicitWidth: 30
                implicitHeight: 30
                ToolTip.visible: hovered
                ToolTip.text: sidebar.shelvesOpen ? qsTr("Fold the shelves away") : qsTr("Show the shelves")
                onClicked: sidebar.toggleShelves()
            }
        }
        ListView {
            id: shelfList
            visible: sidebar.shelvesOpen
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, sidebar.height * 0.34)
            interactive: contentHeight > height
            clip: true
            spacing: 1
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: shelfList.interactive ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff }
            model: win.shelfItems()
            delegate: SidebarItem {
                id: shelfRow
                required property var modelData
                readonly property bool target: shelfDrop.containsDrag && win.shelfTakesBooks(modelData.key)
                width: shelfList.width - (shelfList.interactive ? 10 : 0)
                implicitHeight: 30
                icon: modelData.name ? "◆" : ({ all: "▦", reading: "▸", finished: "✓", epub: "E", pdf: "P" })[modelData.key] || ""
                text: modelData.label
                count: library.counts[modelData.key] || 0
                selected: library.shelf === modelData.key
                border.color: theme.accent
                border.width: target ? 2 : 0
                onClicked: library.shelf = modelData.key
                onRightClicked: if (modelData.name) win.collectionMenuFor(modelData.name)
                DropArea {
                    id: shelfDrop
                    anchors.fill: parent
                    keys: ["shelf-book"]
                    onDropped: d => {
                        if (!win.shelfTakesBooks(shelfRow.modelData.key))
                            return
                        win.dropBooksOn(shelfRow.modelData.key, d.source.ids)
                        d.accept()
                    }
                }
            }
        }

        // The books themselves.
        ListView {
            id: bookList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 2
            model: library.books
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            reuseItems: true
            delegate: Rectangle {
                id: row
                required property var modelData
                width: bookList.width - 8
                height: 54
                radius: Math.min(6, theme.radius)
                readonly property bool open: sidebar.openBookId === modelData.id
                color: open ? Qt.alpha(theme.accent, 0.16) : rowMouse.containsMouse ? "#1d1d22" : "transparent"
                MouseArea {
                    id: rowMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    // Dragging onto a shelf or collection, as in the grid.
                    property bool dragged: false
                    drag.target: win.bookDrag
                    drag.threshold: 6
                    drag.onActiveChanged: if (drag.active && (pressedButtons & Qt.LeftButton)) { dragged = true; win.bookDrag.dragging = true }
                    onPressed: m => {
                        dragged = false
                        if (m.button === Qt.LeftButton) {
                            const p = mapToItem(null, m.x, m.y)
                            win.placeBookDrag([row.modelData.id], row.modelData.title, p.x, p.y)
                        }
                    }
                    onReleased: win.finishBookDrag()
                    onCanceled: win.bookDrag.dragging = false
                    onClicked: mouse => {
                        if (dragged)
                            return
                        if (mouse.button === Qt.RightButton) {
                            bookMenu.book = row.modelData
                            bookMenu.popup()
                        } else {
                            win.openBook(row.modelData.id)
                        }
                    }
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    spacing: 10
                    BookCover {
                        book: row.modelData
                        Layout.preferredWidth: 30
                        Layout.preferredHeight: 44
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Label {
                            Layout.fillWidth: true
                            text: row.modelData.title || ""
                            elide: Text.ElideRight
                            font.pixelSize: 13
                            font.weight: row.open ? Font.DemiBold : Font.Normal
                            color: row.open ? theme.accent : Material.foreground
                        }
                        Label {
                            Layout.fillWidth: true
                            text: row.modelData.author || row.modelData.format.toUpperCase()
                            elide: Text.ElideRight
                            font.pixelSize: 11
                            opacity: 0.5
                        }
                        Rectangle {
                            visible: (row.modelData.progress || 0) > 0
                            Layout.preferredWidth: parent.width * 0.6
                            Layout.preferredHeight: 2
                            color: "#2c2c33"
                            Rectangle {
                                width: parent.width * Math.min(1, row.modelData.progress || 0)
                                height: parent.height
                                color: theme.accent
                            }
                        }
                    }
                }
            }
            Label {
                visible: bookList.count === 0
                anchors.centerIn: parent
                width: parent.width - 24
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                opacity: 0.5
                font.pixelSize: 12
                text: library.search !== "" ? qsTr("No book matches.")
                      : library.totalCount === 0 ? qsTr("Add books with + or by dropping files on the window.")
                      : qsTr("No books here yet.")
            }
        }

        // Learning workspaces: slides linked to the books.
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 4
            Label {
                text: qsTr("Workspaces")
                font.pixelSize: 12
                font.weight: Font.DemiBold
                font.capitalization: Font.AllUppercase
                opacity: 0.55
                Layout.fillWidth: true
            }
            ToolButton {
                text: "+"
                font.pixelSize: 18
                implicitWidth: 30
                implicitHeight: 30
                ToolTip.visible: hovered
                ToolTip.text: qsTr("New workspace for a course's slides")
                onClicked: win.openWorkspace(workspaces.create(qsTr("New workspace")), true)
            }
        }
        Repeater {
            model: workspaces.list
            delegate: SidebarItem {
                required property var modelData
                Layout.fillWidth: true
                implicitHeight: 32
                icon: "▤"
                text: modelData.name
                count: modelData.slides > 0 ? modelData.slides : -1
                selected: sidebar.openBookId === "ws:" + modelData.id
                onClicked: win.openWorkspace(modelData.id)
                onRightClicked: {
                    workspaceMenu.workspace = modelData
                    workspaceMenu.popup()
                }
            }
        }
        Label {
            visible: workspaces.list.length === 0
            Layout.fillWidth: true
            leftPadding: 4
            wrapMode: Text.WordWrap
            text: qsTr("Put a course's slides beside your books, with diagrams and explanations.")
            opacity: 0.45
            font.pixelSize: 12
        }

        // The study tools and settings, as a row of icons.
        Rectangle { Layout.fillWidth: true; Layout.topMargin: 4; implicitHeight: 1; color: "#232329" }
        RowLayout {
            Layout.fillWidth: true
            spacing: 0
            ToolCell { glyph: "✦"; tip: qsTr("Ask about anything you're studying (Ctrl+Shift+K)"); onClicked: win.openAsk() }
            ToolCell { glyph: "⌕"; tip: qsTr("Search all books (Ctrl+Shift+F)"); onClicked: win.openSearch() }
            ToolCell { glyph: "⁂"; tip: qsTr("Knowledge graph"); onClicked: win.openGraph("") }
            ToolCell {
                glyph: "❏"
                tip: cards.dueCount > 0 ? qsTr("Review: %n card(s) due", "", cards.dueCount) : qsTr("Review flashcards")
                dot: cards.dueCount > 0 ? theme.accent : "transparent"
                onClicked: win.openReview()
            }
            ToolCell {
                id: learnCell
                property bool seen: library.setting("learnSeen", false)
                glyph: "?"
                tip: qsTr("Learn Shelf")
                dot: seen ? "transparent" : theme.accent
                onClicked: { seen = true; win.openLearn() }
            }
            ToolCell {
                glyph: "⚙"
                tip: qsTr("Settings: local AI and voices, backup, updates, help")
                // An update waiting, else whether the local AI is set up.
                dot: updater.state === "available" || updater.state === "installed" ? theme.accent
                     : ollama.status === "ready" ? "#6fd08c" : ollama.status === "checking" ? "#55555e" : "#f5b347"
                onClicked: win.openSettings("")
                Component.onCompleted: ollama.refresh()
            }
        }
    }

    // One of the tools along the bottom.
    component ToolCell: ToolButton {
        property string glyph
        property string tip
        property color dot: "transparent"
        Layout.fillWidth: true
        implicitHeight: 38
        text: glyph
        font.pixelSize: 16
        ToolTip.visible: hovered
        ToolTip.text: tip
        ToolTip.delay: 300
        Rectangle {
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 7
            width: 7; height: 7; radius: 3.5
            color: parent.dot
        }
    }

    Menu {
        id: filterMenu
        Material.roundedScale: theme.radius
        MenuItem {
            text: qsTr("New collection…")
            onTriggered: { collectionDialog.forBook = ""; collectionDialog.open() }
        }
        MenuItem {
            enabled: library.shelf.startsWith("collection:")
            text: qsTr("Delete this collection")
            onTriggered: win.deleteCollection(library.shelf.substring(11))
        }
        MenuItem {
            text: qsTr("Sort into collections with AI…")
            onTriggered: win.openSorter()
        }
        MenuSeparator {}
        MenuItem {
            text: qsTr("Sort: %1").arg({ recent: qsTr("Recently read"), title: qsTr("Title"), author: qsTr("Author"), added: qsTr("Date added") }[library.sort] || "")
            onTriggered: {
                const order = ["recent", "title", "author", "added"]
                library.sort = order[(order.indexOf(library.sort) + 1) % order.length]
            }
        }
    }

    Menu {
        id: bookMenu
        property var book: ({})
        Material.roundedScale: theme.radius
        MenuItem {
            text: qsTr("Open")
            onTriggered: win.openBook(bookMenu.book.id)
        }
        MenuItem {
            text: qsTr("Edit details…")
            onTriggered: win.editBook(bookMenu.book)
        }
        // A saved web article: back to where it came from, and its reference.
        MenuItem {
            visible: !!bookMenu.book.source
            height: visible ? implicitHeight : 0
            text: qsTr("Open the original")
            onTriggered: Qt.openUrlExternally(bookMenu.book.source)
        }
        MenuItem {
            visible: !!bookMenu.book.source
            height: visible ? implicitHeight : 0
            text: qsTr("Copy citation (APA)")
            onTriggered: {
                annotations.copyToClipboard(articles.citation(bookMenu.book.id))
                win.showToast(qsTr("Citation copied."))
            }
        }
        Menu {
            title: qsTr("Add to collection")
            Repeater {
                model: library.collections
                delegate: MenuItem {
                    required property string modelData
                    text: modelData
                    checkable: true
                    checked: (bookMenu.book.collections || []).indexOf(modelData) >= 0
                    onTriggered: library.setInCollection(bookMenu.book.id, modelData, checked)
                }
            }
            MenuItem {
                text: qsTr("New collection…")
                onTriggered: { collectionDialog.forBook = bookMenu.book.id; collectionDialog.open() }
            }
        }
        MenuItem {
            text: bookMenu.book.finished ? qsTr("Mark as not finished") : qsTr("Mark as finished")
            onTriggered: library.setFinished(bookMenu.book.id, !bookMenu.book.finished)
        }
        MenuSeparator {}
        MenuItem {
            text: qsTr("Remove from library…")
            onTriggered: { removeDialog.book = bookMenu.book; removeDialog.open() }
        }
    }

    Dialog {
        id: collectionDialog
        property string forBook: ""
        title: qsTr("New collection")
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        width: 380
        standardButtons: Dialog.Ok | Dialog.Cancel
        Material.roundedScale: theme.radius
        onOpened: { nameField.text = ""; nameField.forceActiveFocus() }
        onAccepted: {
            const name = nameField.text.trim()
            if (library.createCollection(name) && forBook !== "")
                library.setInCollection(forBook, name, true)
        }
        TextField {
            id: nameField
            width: parent.width
            placeholderText: qsTr("Name")
            onAccepted: collectionDialog.accept()
        }
    }

    Dialog {
        id: removeDialog
        property var book: ({})
        title: qsTr("Remove “%1”?").arg(book.title || "")
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        width: 420
        standardButtons: Dialog.Cancel | Dialog.Ok
        Material.roundedScale: theme.radius
        onAccepted: library.remove(book.id)
        Label {
            width: parent.width
            wrapMode: Text.WordWrap
            text: qsTr("It leaves your library and its reading position is forgotten. The file itself stays where it is.")
            opacity: 0.75
        }
    }

    Menu {
        id: workspaceMenu
        property var workspace: ({})
        Material.roundedScale: theme.radius
        MenuItem {
            text: qsTr("Open")
            onTriggered: win.openWorkspace(workspaceMenu.workspace.id)
        }
        MenuItem {
            text: qsTr("Delete workspace…")
            onTriggered: { deleteWorkspaceDialog.workspace = workspaceMenu.workspace; deleteWorkspaceDialog.open() }
        }
    }

    Dialog {
        id: deleteWorkspaceDialog
        property var workspace: ({})
        title: qsTr("Delete “%1”?").arg(workspace.name || "")
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        width: 420
        standardButtons: Dialog.Cancel | Dialog.Ok
        Material.roundedScale: theme.radius
        onAccepted: win.deleteWorkspace(workspace.id)
        Label {
            width: parent.width
            wrapMode: Text.WordWrap
            text: qsTr("Its copies of the slides, its links and its explanations are deleted. Your own slide files and books stay where they are.")
            opacity: 0.75
        }
    }
}
