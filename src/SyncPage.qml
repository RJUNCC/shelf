import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Settings › Sync: the same library on every computer, through a folder
// that OneDrive, Google Drive or Dropbox already keeps in sync.
Item {
    id: page

    readonly property bool on: sync.folder !== ""

    // "just now", "5 min ago", "3 h ago", or the date.
    function ago(ms) {
        void win.clock   // re-read every minute
        if (!ms)
            return qsTr("never")
        const minutes = Math.floor((Date.now() - ms) / 60000)
        if (minutes < 1)
            return qsTr("just now")
        if (minutes < 60)
            return qsTr("%1 min ago").arg(minutes)
        if (minutes < 24 * 60)
            return qsTr("%1 h ago").arg(Math.floor(minutes / 60))
        return new Date(ms).toLocaleDateString(Qt.locale(), Locale.ShortFormat)
    }
    function size(bytes) {
        if (bytes < 1e6)
            return qsTr("%1 KB").arg(Math.max(1, Math.round(bytes / 1e3)))
        if (bytes < 1e9)
            return qsTr("%1 MB").arg(Math.round(bytes / 1e6))
        return qsTr("%1 GB").arg((bytes / 1e9).toFixed(1))
    }

    ScrollView {
        id: scroller
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            width: scroller.availableWidth
            spacing: 14

            Label { text: qsTr("Sync"); font.pixelSize: 18; font.weight: Font.DemiBold }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.pixelSize: 12
                opacity: 0.65
                text: qsTr("Keep your books, reading places, highlights, notes, flashcards and workspaces the same on your computers. Shelf uses a folder that OneDrive, Google Drive or Dropbox already keeps in sync, so nothing goes anywhere else.")
            }

            // Off: how to turn it on.
            ColumnLayout {
                visible: !page.on
                Layout.fillWidth: true
                spacing: 12

                Repeater {
                    model: [
                        qsTr("Choose a folder inside OneDrive, Google Drive or Dropbox. Shelf makes a “Shelf” folder in it."),
                        qsTr("On each of your other computers, open Settings › Sync and choose the same cloud folder."),
                        qsTr("That's it. Changes go across within a minute or so, whenever both computers are online.")
                    ]
                    delegate: RowLayout {
                        required property string modelData
                        required property int index
                        Layout.fillWidth: true
                        spacing: 10
                        Rectangle {
                            Layout.alignment: Qt.AlignTop
                            implicitWidth: 22; implicitHeight: 22; radius: 11
                            color: "#26262d"
                            Label { anchors.centerIn: parent; text: index + 1; font.pixelSize: 12; font.weight: Font.DemiBold }
                        }
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            font.pixelSize: 13
                            text: modelData
                        }
                    }
                }
                AccentButton {
                    text: qsTr("Choose a folder…")
                    onClicked: sync.chooseFolder()
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    font.pixelSize: 11
                    opacity: 0.5
                    text: Qt.platform.os === "windows"
                          ? qsTr("OneDrive comes with Windows; its folder is in your user folder. Google Drive and Dropbox have Windows apps that add theirs.")
                          : qsTr("On Linux, keep a folder in sync first, for example with the onedrive client or rclone for Google Drive, then choose it here.")
                }
            }

            // On: what's happening.
            ColumnLayout {
                visible: page.on
                Layout.fillWidth: true
                spacing: 12

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: statusRow.implicitHeight + 20
                    radius: Math.min(8, theme.radius)
                    color: sync.state === "failed" ? "#2a1c1c" : "#1f1f25"
                    border.color: sync.state === "failed" ? "#7a3a3a" : "#2c2c33"
                    RowLayout {
                        id: statusRow
                        anchors.fill: parent
                        anchors.margins: 10
                        spacing: 10
                        BusyIndicator {
                            visible: sync.state === "working"
                            running: visible
                            Layout.preferredWidth: 20
                            Layout.preferredHeight: 20
                        }
                        Label {
                            visible: sync.state !== "working"
                            text: sync.state === "failed" ? "!" : sync.state === "waiting" ? "…" : "✓"
                            font.pixelSize: 16
                            font.weight: Font.DemiBold
                            color: sync.state === "failed" ? "#ff8a80" : sync.state === "waiting" ? "#f5b347" : "#6fd08c"
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                font.pixelSize: 13
                                color: sync.state === "failed" ? "#ff8a80" : "#e0e0e4"
                                text: sync.state === "failed" ? sync.message
                                    : sync.state === "working" ? qsTr("Syncing…")
                                    : sync.state === "waiting" ? sync.message
                                    : qsTr("Up to date")
                            }
                            Label {
                                Layout.fillWidth: true
                                font.pixelSize: 11
                                opacity: 0.55
                                text: qsTr("Last synced %1").arg(page.ago(sync.lastSync))
                                      + (sync.usedBytes > 0 ? " · " + qsTr("%1 of books and slides in the folder").arg(page.size(sync.usedBytes)) : "")
                            }
                        }
                        Button {
                            flat: true
                            text: qsTr("Sync now")
                            enabled: sync.state !== "working"
                            onClicked: sync.syncNow()
                        }
                    }
                }

                SectionLabel { text: qsTr("Folder") }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Label {
                        Layout.fillWidth: true
                        text: sync.folder
                        elide: Text.ElideMiddle
                        font.pixelSize: 13
                        ToolTip.visible: folderHover.hovered
                        ToolTip.text: sync.folder
                        HoverHandler { id: folderHover }
                    }
                    Button { flat: true; text: qsTr("Change…"); onClicked: sync.chooseFolder() }
                    Button { flat: true; text: qsTr("Open"); onClicked: sync.openFolder() }
                }

                SectionLabel { text: qsTr("Your other computers") }
                Label {
                    visible: sync.devices.length === 0
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    font.pixelSize: 12
                    opacity: 0.6
                    text: qsTr("None yet. On another computer, choose the same cloud folder in Settings › Sync.")
                }
                Repeater {
                    model: sync.devices
                    delegate: RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 10
                        Label { text: "▭"; font.pixelSize: 15; opacity: 0.6 }
                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            font.pixelSize: 13
                            text: modelData.name + (modelData.system ? "  ·  " + modelData.system : "")
                        }
                        Label {
                            font.pixelSize: 12
                            opacity: 0.55
                            text: qsTr("synced %1").arg(page.ago(modelData.lastSync))
                        }
                    }
                }

                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: "#2c2c33" }

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    font.pixelSize: 11
                    opacity: 0.5
                    text: qsTr("Your books and slides are copied into the folder once each, so it takes about as much cloud space as they do. Downloaded voices and the local AI stay on each computer.")
                }
                Button {
                    text: qsTr("Stop syncing on this computer")
                    flat: true
                    onClicked: sync.stop()
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Your library here stays as it is, and so does the folder.")
                }
            }
            Item { implicitHeight: 4 }
        }
    }

    component SectionLabel: Label {
        font.pixelSize: 11
        font.weight: Font.DemiBold
        font.capitalization: Font.AllUppercase
        opacity: 0.55
    }
}
