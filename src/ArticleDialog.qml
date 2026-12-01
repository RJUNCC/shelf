import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// "Save a web article": paste (or drop) a link, and Shelf saves the article
// as a book that starts with its APA citation.
Dialog {
    id: dialog

    function openWith(link) {
        if (articles.state === "done" || articles.state === "failed")
            articles.reset()
        linkField.text = link || articles.clipboardLink()
        open()
        if (link && articles.state === "")
            dialog.save()
    }
    function save() {
        if (!articles.isLink(linkField.text.trim()))
            return
        library.setSetting("articles:furtherReading", furtherReading.checked)
        articles.save(linkField.text.trim(), furtherReading.checked ? qsTr("Further reading") : "")
    }
    readonly property bool busy: ["loading", "extracting", "pictures", "saving"].indexOf(articles.state) >= 0

    title: qsTr("Save a web article")
    anchors.centerIn: parent
    modal: true
    width: 480
    closePolicy: busy ? Popup.NoAutoClose : Popup.CloseOnEscape
    Material.roundedScale: theme.radius
    Material.background: "#1f1f25"
    background: Rectangle { color: "#1f1f25"; radius: theme.radius; border.color: "#2c2c33" }
    onOpened: if (!busy) { linkField.forceActiveFocus(); linkField.selectAll() }

    Connections {
        target: articles
        function onSaved(bookId, title) {
            if (!dialog.visible)
                return
            dialog.close()
            win.showToast(articles.existing ? qsTr("“%1” was already saved.").arg(title) : qsTr("Saved “%1”.").arg(title),
                          qsTr("Open"), () => win.openBook(bookId))
            articles.reset()
        }
    }

    ColumnLayout {
        width: parent.width
        spacing: 10

        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            font.pixelSize: 13
            opacity: 0.7
            text: qsTr("Shelf keeps the article's text and pictures, without ads or menus, as a book you can read and highlight here and on your other computers. Its first page cites it (APA).")
        }
        TextField {
            id: linkField
            Layout.fillWidth: true
            enabled: !dialog.busy
            placeholderText: qsTr("https://…")
            inputMethodHints: Qt.ImhUrlCharactersOnly
            onAccepted: dialog.save()
        }
        CheckBox {
            id: furtherReading
            enabled: !dialog.busy
            text: qsTr("Add it to “Further reading”")
            checked: library.setting("articles:furtherReading", true)
        }

        RowLayout {
            visible: dialog.busy
            Layout.fillWidth: true
            spacing: 10
            BusyIndicator { running: dialog.busy; Layout.preferredWidth: 24; Layout.preferredHeight: 24 }
            Label {
                Layout.fillWidth: true
                text: ({ loading: qsTr("Loading the page…"), extracting: qsTr("Finding the article…"),
                         pictures: qsTr("Saving its pictures…"), saving: qsTr("Making the book…") })[articles.state] || ""
            }
        }
        Label {
            visible: articles.state === "failed"
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: "#ff8a80"
            text: articles.error
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 6
            Item { Layout.fillWidth: true }
            Button {
                flat: true
                text: qsTr("Cancel")
                onClicked: { if (dialog.busy) articles.cancel(); dialog.close() }
            }
            AccentButton {
                text: qsTr("Save")
                enabled: !dialog.busy && articles.isLink(linkField.text.trim())
                onClicked: dialog.save()
            }
        }
    }
}
