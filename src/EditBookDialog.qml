import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Renames a book: its title and author as the library shows them, here and
// on the user's other computers. The file itself is never changed.
Dialog {
    id: dialog
    property var book: ({})

    function openFor(b) {
        book = b
        titleField.text = b.title || ""
        authorField.text = b.author || ""
        open()
    }

    title: qsTr("Edit details")
    anchors.centerIn: parent
    modal: true
    width: 420
    standardButtons: Dialog.Save | Dialog.Cancel
    Material.roundedScale: theme.radius
    Material.background: "#1f1f25"
    background: Rectangle { color: "#1f1f25"; radius: theme.radius; border.color: "#2c2c33" }
    onOpened: { titleField.forceActiveFocus(); titleField.selectAll() }
    onAccepted: {
        const title = titleField.text.trim(), author = authorField.text.trim()
        if (title !== "" && (title !== (book.title || "") || author !== (book.author || "")))
            library.editBook(book.id, title, author)
    }

    ColumnLayout {
        width: parent.width
        spacing: 10
        Label { text: qsTr("Title"); font.pixelSize: 12; opacity: 0.6 }
        TextField {
            id: titleField
            Layout.fillWidth: true
            onAccepted: dialog.accept()
        }
        Label { text: qsTr("Author"); font.pixelSize: 12; opacity: 0.6 }
        TextField {
            id: authorField
            Layout.fillWidth: true
            onAccepted: dialog.accept()
        }
        Button {
            visible: dialog.book.edited === true
            flat: true
            text: qsTr("Use the book's own title and author")
            onClicked: {
                library.editBook(dialog.book.id, "", "")
                dialog.close()
            }
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            font.pixelSize: 11
            opacity: 0.5
            text: qsTr("Only Shelf shows the new name; the file stays as it is.")
        }
    }
}
