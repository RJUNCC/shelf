import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The shelves and collections as a row of chips, each with its count: one
// click shows it, books dropped on a collection join it (on Finished, are
// marked finished), and a right-click renames or deletes a collection.
ListView {
    id: chips
    signal newCollection()

    orientation: ListView.Horizontal
    spacing: 8
    clip: true
    implicitHeight: 34
    boundsBehavior: Flickable.StopAtBounds
    model: win.shelfItems().concat([{ key: "+", label: "+" }])

    delegate: Rectangle {
        id: chip
        required property var modelData
        readonly property bool add: modelData.key === "+"
        readonly property bool selected: library.shelf === modelData.key
        readonly property bool target: drop.containsDrag && win.shelfTakesBooks(modelData.key)
        readonly property int count: add ? -1 : (library.counts[modelData.key] || 0)

        height: 34
        width: add ? 34 : row.implicitWidth + 26
        radius: 17
        color: selected ? theme.accent : target ? Qt.alpha(theme.accent, 0.25) : mouse.containsMouse ? "#26262d" : "#1d1d22"
        border.color: target ? theme.accent : selected ? theme.accent : "#2e2e36"
        border.width: target ? 2 : 1

        RowLayout {
            id: row
            anchors.centerIn: parent
            spacing: 6
            Label {
                text: chip.modelData.label
                font.pixelSize: chip.add ? 18 : 13
                font.weight: chip.selected ? Font.DemiBold : Font.Normal
                color: chip.selected ? theme.accentForeground : Material.foreground
            }
            Label {
                visible: chip.count >= 0
                text: chip.count.toLocaleString(Qt.locale(), 'f', 0)
                font.pixelSize: 12
                opacity: chip.selected ? 0.75 : 0.5
                color: chip.selected ? theme.accentForeground : Material.foreground
            }
        }

        MouseArea {
            id: mouse
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            cursorShape: Qt.PointingHandCursor
            onClicked: m => {
                if (chip.add)
                    chips.newCollection()
                else if (m.button === Qt.RightButton && chip.modelData.name)
                    win.collectionMenuFor(chip.modelData.name)
                else if (m.button === Qt.LeftButton)
                    library.shelf = chip.modelData.key
            }
            ToolTip.visible: containsMouse && (chip.add || !!chip.modelData.name)
            ToolTip.delay: 600
            ToolTip.text: chip.add ? qsTr("New collection (Ctrl+N)")
                                   : qsTr("Drop books here to add them; right-click to rename or delete")
        }

        DropArea {
            id: drop
            anchors.fill: parent
            keys: ["shelf-book"]
            onDropped: d => {
                if (!win.shelfTakesBooks(chip.modelData.key))
                    return
                win.dropBooksOn(chip.modelData.key, d.source.ids)
                d.accept()
            }
        }
    }
}
