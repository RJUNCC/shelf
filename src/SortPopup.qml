import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Sorts books into collections with the local AI: choose the collections
// and what happens to books that fit none, watch it sort, then look over
// where each book would go and change any before applying.
Popup {
    id: sheet
    anchors.centerIn: Overlay.overlay
    width: Math.min(640, (parent ? parent.width : 680) - 40)
    height: Math.min(640, (parent ? parent.height : 680) - 40)
    modal: true
    focus: true
    padding: 0
    closePolicy: sorter.state === "sorting" ? Popup.NoAutoClose : Popup.CloseOnEscape
    Material.roundedScale: theme.radius
    background: Rectangle { color: "#18181d"; radius: theme.radius; border.color: "#2c2c33" }

    // The collections to sort into, as typed by the user.
    property var names: []
    property bool onlyUnsorted: true
    property int unsortedCount: 0
    property int allCount: 0
    readonly property int count: onlyUnsorted ? unsortedCount : allCount
    property string leftovers: "unsorted"
    // Review: id → collection ("" = leave as it is), and renamed new collections.
    property var choice: ({})
    property int choiceRevision: 0
    property var renames: ({})

    function start() {
        names = library.collections.filter(c => c !== qsTr("Unsorted"))
        unsortedCount = sorter.bookIds(true).length
        allCount = sorter.bookIds(false).length
        onlyUnsorted = unsortedCount > 0
        leftovers = library.setting("sort:leftovers", "unsorted")
        if (sorter.state !== "sorting")
            sorter.cancel()
        open()
    }
    function addName(text) {
        const name = text.trim()
        if (name === "" || names.some(n => n.toLowerCase() === name.toLowerCase()))
            return
        names = names.concat([name])
    }
    function begin() {
        library.setSetting("sort:leftovers", leftovers)
        sorter.start(names, sorter.bookIds(onlyUnsorted), names.length === 0 ? "invent" : leftovers)
    }
    function nameOf(collection) { return renames[collection] !== undefined ? renames[collection] : collection }
    function apply() {
        const list = sorter.proposal.map(p => ({ id: p.id, collection: choice[p.id] !== undefined ? nameOf(choice[p.id]) : nameOf(p.collection) }))
        const moved = sorter.apply(list)
        sheet.close()
        if (moved > 0)
            win.showToast(qsTr("Sorted %n book(s) into collections.", "", moved), qsTr("Undo"), () => sorter.undo())
    }

    Connections {
        target: sorter
        function onChanged() {
            if (sorter.state === "review") {
                sheet.choice = ({})
                sheet.renames = ({})
                sheet.choiceRevision++
            }
        }
    }
    onClosed: if (sorter.state !== "sorting") sorter.cancel()

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 24
        spacing: 14

        RowLayout {
            Layout.fillWidth: true
            Label {
                text: qsTr("Sort into collections")
                font.pixelSize: 20
                font.weight: Font.DemiBold
            }
            Item { Layout.fillWidth: true }
            ToolbarButton {
                iconName: "close"
                tip: qsTr("Close (Esc)")
                onClicked: { sorter.cancel(); sheet.close() }
            }
        }

        // 1. What to sort into.
        ScrollView {
            id: setup
            visible: sorter.state === "" || sorter.state === "failed"
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true

            ColumnLayout {
                width: setup.availableWidth
                spacing: 12

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    font.pixelSize: 13
                    opacity: 0.7
                    text: qsTr("The local AI reads each book's title, author and description and puts it in the collection that fits best. You'll see where everything goes before anything changes.")
                }

                SectionLabel { text: qsTr("Collections") }
                Flow {
                    Layout.fillWidth: true
                    spacing: 6
                    Repeater {
                        model: sheet.names
                        delegate: Rectangle {
                            required property string modelData
                            height: 30
                            width: chipRow.implicitWidth + 16
                            radius: 15
                            color: "#26262d"
                            border.color: "#34343c"
                            RowLayout {
                                id: chipRow
                                anchors.centerIn: parent
                                spacing: 4
                                Label { text: modelData; font.pixelSize: 13 }
                                ToolButton {
                                    text: "✕"
                                    font.pixelSize: 11
                                    implicitWidth: 22
                                    implicitHeight: 22
                                    onClicked: sheet.names = sheet.names.filter(n => n !== modelData)
                                }
                            }
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    TextField {
                        id: newName
                        Layout.fillWidth: true
                        placeholderText: sheet.names.length === 0 ? qsTr("Add a collection, like Biology or Fantasy") : qsTr("Add another")
                        onAccepted: { sheet.addName(text); text = "" }
                    }
                    Button {
                        flat: true
                        text: qsTr("Add")
                        enabled: newName.text.trim() !== ""
                        onClicked: { sheet.addName(newName.text); newName.text = "" }
                    }
                }
                Label {
                    visible: sheet.names.length === 0
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    font.pixelSize: 12
                    opacity: 0.6
                    text: qsTr("With no collections listed, the AI names them for you.")
                }

                SectionLabel { text: qsTr("Books that don't fit") }
                ColumnLayout {
                    enabled: sheet.names.length > 0
                    spacing: 0
                    RadioButton {
                        text: qsTr("Put them in “Unsorted”")
                        checked: sheet.leftovers === "unsorted"
                        onClicked: sheet.leftovers = "unsorted"
                    }
                    RadioButton {
                        text: qsTr("Let the AI make new collections for them")
                        checked: sheet.leftovers === "invent" || sheet.names.length === 0
                        onClicked: sheet.leftovers = "invent"
                    }
                }

                SectionLabel { text: qsTr("Which books") }
                ColumnLayout {
                    spacing: 0
                    RadioButton {
                        text: qsTr("Books not in a collection (%1)").arg(sheet.unsortedCount)
                        checked: sheet.onlyUnsorted
                        onClicked: sheet.onlyUnsorted = true
                    }
                    RadioButton {
                        text: qsTr("All books (%1)").arg(sheet.allCount)
                        checked: !sheet.onlyUnsorted
                        onClicked: sheet.onlyUnsorted = false
                    }
                }
                CheckBox {
                    text: qsTr("Also sort new books when I add them")
                    checked: library.setting("sort:newBooks", false)
                    onToggled: library.setSetting("sort:newBooks", checked)
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    font.pixelSize: 11
                    opacity: 0.5
                    text: qsTr("New books go into your collections straight away, with Undo.")
                }

                Rectangle {
                    visible: sorter.state === "failed"
                    Layout.fillWidth: true
                    implicitHeight: failText.implicitHeight + 20
                    radius: Math.min(8, theme.radius)
                    color: "#2a1c1c"
                    border.color: "#7a3a3a"
                    Label {
                        id: failText
                        anchors.fill: parent
                        anchors.margins: 10
                        wrapMode: Text.WordWrap
                        color: "#ff8a80"
                        text: sorter.error
                    }
                }
                RowLayout {
                    visible: { ollama.status; return !sorter.ready() }
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        font.pixelSize: 13
                        color: "#f5b347"
                        text: qsTr("Sorting needs the local AI.")
                    }
                    Button { flat: true; text: qsTr("Set it up…"); onClicked: { sheet.close(); win.openAiSettings() } }
                }
            }
        }

        // 2. Sorting.
        ColumnLayout {
            visible: sorter.state === "sorting"
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 12
            Item { Layout.fillHeight: true }
            BusyIndicator { Layout.alignment: Qt.AlignHCenter; running: parent.visible }
            Label {
                Layout.alignment: Qt.AlignHCenter
                font.pixelSize: 15
                text: sorter.done === 0 ? qsTr("Reading %n book(s)…", "", sorter.total)
                                        : qsTr("Sorted %1 of %2…").arg(sorter.done).arg(sorter.total)
            }
            ProgressBar {
                Layout.alignment: Qt.AlignHCenter
                Layout.preferredWidth: 280
                from: 0; to: Math.max(1, sorter.total); value: sorter.done
            }
            Item { Layout.fillHeight: true }
        }

        // 3. Review.
        ListView {
            id: review
            visible: sorter.state === "review"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 2
            model: sorter.proposal
            ScrollBar.vertical: ScrollBar {}
            delegate: ColumnLayout {
                id: row
                required property var modelData
                required property int index
                width: review.width - 12
                spacing: 2
                readonly property string current: { sheet.choiceRevision; return sheet.choice[modelData.id] !== undefined ? sheet.choice[modelData.id] : modelData.collection }
                readonly property bool firstOfGroup: index === 0 || sorter.proposal[index - 1].collection !== modelData.collection

                // The collection's name above its first book; a new one can be renamed.
                RowLayout {
                    visible: row.firstOfGroup
                    Layout.topMargin: row.index === 0 ? 0 : 12
                    spacing: 8
                    Label {
                        visible: !row.modelData.isNew
                        text: row.modelData.collection
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                    }
                    TextField {
                        visible: row.modelData.isNew
                        Layout.preferredWidth: 220
                        implicitHeight: 30
                        topPadding: 4
                        bottomPadding: 4
                        leftPadding: 6
                        background: Rectangle {
                            color: "transparent"
                            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: theme.accent; opacity: 0.6 }
                        }
                        text: sheet.nameOf(row.modelData.collection)
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        onTextEdited: {
                            const r = sheet.renames
                            r[row.modelData.collection] = text.trim() || row.modelData.collection
                            sheet.renames = r
                        }
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("A new collection: rename it if you like")
                    }
                    Label {
                        visible: row.modelData.isNew
                        text: qsTr("new")
                        font.pixelSize: 11
                        color: theme.accent
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    CheckBox {
                        checked: row.current !== ""
                        onToggled: {
                            sheet.choice[row.modelData.id] = checked ? row.modelData.collection : ""
                            sheet.choiceRevision++
                        }
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Untick to leave this book where it is")
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0
                        opacity: row.current === "" ? 0.45 : 1
                        Label { Layout.fillWidth: true; elide: Text.ElideRight; text: row.modelData.title; font.pixelSize: 13 }
                        Label { Layout.fillWidth: true; elide: Text.ElideRight; text: row.modelData.author || ""; font.pixelSize: 11; opacity: 0.55; visible: text !== "" }
                    }
                    ComboBox {
                        Layout.preferredWidth: 180
                        implicitHeight: 36
                        flat: true
                        enabled: row.current !== ""
                        model: { sheet.renames; return sorter.targets.map(t => sheet.nameOf(t)) }
                        currentIndex: Math.max(0, sorter.targets.indexOf(row.current === "" ? row.modelData.collection : row.current))
                        onActivated: (index) => {
                            sheet.choice[row.modelData.id] = sorter.targets[index]
                            sheet.choiceRevision++
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                visible: sorter.state === "review"
                font.pixelSize: 12
                opacity: 0.6
                text: qsTr("Change where any book goes, then apply. Collections you didn't list stay as they are.")
                wrapMode: Text.WordWrap
            }
            Item { Layout.fillWidth: true; visible: sorter.state !== "review" }
            Button {
                flat: true
                text: sorter.state === "review" ? qsTr("Start over") : qsTr("Cancel")
                onClicked: sorter.state === "sorting" || sorter.state === "review" ? sorter.cancel() : sheet.close()
            }
            AccentButton {
                visible: sorter.state !== "sorting"
                text: sorter.state === "review" ? qsTr("Apply") : qsTr("Sort %n book(s)", "", sheet.count)
                enabled: { ollama.status; return sorter.state === "review" || (sorter.ready() && sheet.count > 0) }
                onClicked: sorter.state === "review" ? sheet.apply() : sheet.begin()
            }
        }
    }

    component SectionLabel: Label {
        font.pixelSize: 11
        font.weight: Font.DemiBold
        font.capitalization: Font.AllUppercase
        opacity: 0.55
    }
}
