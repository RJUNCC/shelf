import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import "passage.js" as Passage

// Ask Shelf: a question about anything being studied, answered from the
// books and slides in scope with citations, the passages worth reading
// (they open where they are), and encyclopedia articles to save as books.
Popup {
    id: sheet
    anchors.centerIn: Overlay.overlay
    width: Math.min(820, (parent ? parent.width : 860) - 40)
    height: Math.min(760, (parent ? parent.height : 800) - 40)
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape
    Material.roundedScale: theme.radius
    background: Rectangle { color: "#18181d"; radius: theme.radius; border.color: "#2c2c33" }

    property string scope: "all"
    readonly property bool busy: asker.state === "finding" || asker.state === "thinking"

    // Opens scoped to where the user is: the workspace or book on screen.
    function openHere() {
        const tab = win.currentTab > 0 && win.currentTab <= tabs.count ? tabs.get(win.currentTab - 1) : null
        scope = !tab ? "all" : tab.format === "workspace" ? "workspace:" + tab.bookId.slice(3) : "book:" + tab.bookId
        open()
    }
    function scopes() {
        const list = [{ key: "all", label: qsTr("Everything") }]
        for (const w of workspaces.list)
            list.push({ key: "workspace:" + w.id, label: w.name })
        const tab = win.currentTab > 0 && win.currentTab <= tabs.count ? tabs.get(win.currentTab - 1) : null
        if (tab && tab.format !== "workspace")
            list.push({ key: "book:" + tab.bookId, label: tab.title })
        if (scope.startsWith("book:") && !list.some(s => s.key === scope))
            list.push({ key: scope, label: asker.scopeName(scope) })
        return list
    }
    function send() {
        const q = question.text.trim()
        if (q === "" || busy)
            return
        asker.ask(q, scope)
        question.text = ""
    }
    function openPassage(p, question) {
        if (p.kind === "slide")
            win.openWorkspaceAt(p.id, p.deckId, p.target)
        else
            win.openBookAt(p.id, p.format === "pdf" ? parseInt(p.target) : p.target, { words: Passage.words(question || "") })
        sheet.close()
    }
    // "[2]" become links to their passage.
    function linked(answer) { return answer.replace(/\[(\d+)\]/g, (m, n) => "[&#91;" + n + "&#93;](source:" + n + ")") }

    onOpened: { question.forceActiveFocus(); if (ollama.status !== "ready") ollama.refresh() }
    onClosed: if (busy) asker.cancel()
    Connections {
        target: asker
        function onChanged() { Qt.callLater(() => answers.positionViewAtEnd()) }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 22
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Label { text: qsTr("Ask"); font.pixelSize: 20; font.weight: Font.DemiBold }
            ComboBox {
                id: scopeBox
                Layout.preferredWidth: 260
                textRole: "label"
                valueRole: "key"
                model: sheet.scopes()
                currentIndex: Math.max(0, indexOfValue(sheet.scope))
                onActivated: sheet.scope = currentValue
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Where to look for the answer")
            }
            Item { Layout.fillWidth: true }
            Button {
                flat: true
                visible: asker.history.length > 0
                text: qsTr("New conversation")
                onClicked: asker.clear()
            }
            ToolbarButton { iconName: "close"; tip: qsTr("Close (Esc)"); onClicked: sheet.close() }
        }

        // The conversation.
        ListView {
            id: answers
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 18
            model: asker.history
            ScrollBar.vertical: ScrollBar {}

            Column {
                anchors.centerIn: parent
                width: Math.min(parent.width - 40, 520)
                spacing: 10
                visible: answers.count === 0
                Label {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    font.pixelSize: 16
                    text: qsTr("What would you like to understand?")
                }
                Label {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    opacity: 0.6
                    text: qsTr("Shelf looks through your books and slides, explains with references to them, points you to the passages worth reading, and finds articles you can save as books.")
                }
                Label {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    opacity: 0.45
                    font.italic: true
                    text: qsTr("“I don't really understand MapReduce” · “What's the difference between a NameNode and a DataNode?”")
                }
            }

            delegate: ColumnLayout {
                id: entry
                required property var modelData
                required property int index
                width: answers.width - 14
                spacing: 10

                // The question.
                Rectangle {
                    Layout.alignment: Qt.AlignRight
                    Layout.maximumWidth: entry.width * 0.8
                    implicitWidth: qLabel.implicitWidth + 24
                    implicitHeight: qLabel.implicitHeight + 16
                    radius: 12
                    color: Qt.alpha(theme.accent, 0.16)
                    Label {
                        id: qLabel
                        anchors.centerIn: parent
                        width: Math.min(implicitWidth, entry.width * 0.8 - 24)
                        wrapMode: Text.WordWrap
                        text: entry.modelData.question
                    }
                }

                RowLayout {
                    visible: !!entry.modelData.pending
                    spacing: 8
                    BusyIndicator { running: parent.visible; Layout.preferredWidth: 22; Layout.preferredHeight: 22 }
                    Label {
                        opacity: 0.7
                        text: asker.state === "finding" ? qsTr("Looking through %1…").arg(asker.scopeName(entry.modelData.scope))
                                                        : qsTr("Thinking it through (a minute or so)…")
                    }
                }

                // The explanation.
                RichText {
                    Layout.fillWidth: true
                    visible: !!entry.modelData.answer
                    text: entry.modelData.answer ? sheet.linked(entry.modelData.answer) : ""
                    // The passages show as "Read these" below; [n] still link.
                    sources: []
                    flickable: answers
                    background: "#18181d"
                    onLinkActivated: link => {
                        if (link.startsWith("source:")) {
                            const n = parseInt(link.slice(7))
                            const p = (entry.modelData.passages || []).find(x => x.n === n)
                            if (p)
                                sheet.openPassage(p, entry.modelData.question)
                        } else {
                            Qt.openUrlExternally(link)
                        }
                    }
                }
                Label {
                    visible: !!entry.modelData.noAi
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    opacity: 0.7
                    text: qsTr("The local AI isn't set up, so here is what your books and slides say about it.")
                }
                Label {
                    visible: !!entry.modelData.general
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    font.pixelSize: 12
                    opacity: 0.55
                    text: qsTr("Nothing in %1 matched, so this is from general knowledge.").arg(asker.scopeName(entry.modelData.scope))
                }

                // What to read.
                Label {
                    visible: (entry.modelData.read || []).length > 0
                    text: qsTr("Read these")
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                    font.capitalization: Font.AllUppercase
                    opacity: 0.55
                }
                Repeater {
                    model: entry.modelData.read || []
                    delegate: Rectangle {
                        id: card
                        required property var modelData
                        Layout.fillWidth: true
                        implicitHeight: cardColumn.implicitHeight + 18
                        radius: Math.min(8, theme.radius)
                        color: cardMouse.containsMouse ? "#24242b" : "#1f1f25"
                        border.color: "#2c2c33"
                        ColumnLayout {
                            id: cardColumn
                            anchors.fill: parent
                            anchors.margins: 9
                            spacing: 3
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6
                                Label { text: "[" + card.modelData.n + "]"; color: theme.accent; font.weight: Font.DemiBold }
                                Label {
                                    Layout.fillWidth: true
                                    elide: Text.ElideRight
                                    font.weight: Font.DemiBold
                                    text: (card.modelData.passage.kind === "slide" ? "▤ " : "📖 ") + card.modelData.passage.title + " · " + card.modelData.passage.label
                                }
                                Label { text: qsTr("Open") + " →"; color: theme.accent; font.pixelSize: 12 }
                            }
                            Label {
                                visible: card.modelData.why !== ""
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                font.pixelSize: 13
                                text: card.modelData.why
                            }
                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                maximumLineCount: 2
                                elide: Text.ElideRight
                                font.pixelSize: 12
                                opacity: 0.55
                                text: card.modelData.passage.text
                            }
                        }
                        MouseArea {
                            id: cardMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: sheet.openPassage(card.modelData.passage, entry.modelData.question)
                        }
                    }
                }

                // Further reading.
                Label {
                    visible: (entry.modelData.learnMore || []).length > 0
                    text: qsTr("Learn more")
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                    font.capitalization: Font.AllUppercase
                    opacity: 0.55
                }
                Repeater {
                    model: entry.modelData.learnMore || []
                    delegate: RowLayout {
                        id: more
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 10
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 0
                            Label {
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                                text: more.modelData.title
                                font.weight: Font.DemiBold
                            }
                            Label {
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                                text: more.modelData.description || more.modelData.url
                                font.pixelSize: 12
                                opacity: 0.55
                            }
                        }
                        Button {
                            flat: true
                            text: more.modelData.bookId ? qsTr("Open") : qsTr("Save as book")
                            onClicked: {
                                if (more.modelData.bookId) {
                                    win.openBook(more.modelData.bookId)
                                    sheet.close()
                                } else {
                                    win.saveArticle(more.modelData.url)
                                }
                            }
                        }
                        Button {
                            flat: true
                            visible: !more.modelData.bookId
                            text: qsTr("View")
                            onClicked: Qt.openUrlExternally(more.modelData.url)
                        }
                    }
                }

                // A lesson, drawn, from the same passages.
                Button {
                    visible: !!entry.modelData.answer && ollama.status === "ready"
                    flat: true
                    text: qsTr("Explain it visually")
                    onClicked: {
                        const passages = (entry.modelData.passages || []).slice(0, 4)
                        win.explainVisually({ key: "ask:" + entry.modelData.question, title: entry.modelData.question,
                                              text: entry.modelData.question, notes: "",
                                              passages: passages.map(p => ({ label: p.title + " · " + p.label, text: p.text })),
                                              sources: [], question: entry.modelData.question })
                        sheet.close()
                    }
                }
            }
        }

        Label {
            visible: asker.state === "failed"
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: "#ff8a80"
            text: asker.error
        }
        RowLayout {
            visible: ollama.status !== "ready"
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                font.pixelSize: 12
                color: "#f5b347"
                text: qsTr("Explanations need the local AI. Without it, Ask still finds the passages and articles.")
            }
            Button { flat: true; text: qsTr("Set it up…"); onClicked: { sheet.close(); win.openAiSettings() } }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TextField {
                id: question
                Layout.fillWidth: true
                placeholderText: asker.history.length ? qsTr("Ask a follow-up…") : qsTr("Ask anything about what you're studying…")
                enabled: !sheet.busy
                onAccepted: sheet.send()
            }
            Button {
                flat: true
                visible: sheet.busy
                text: qsTr("Stop")
                onClicked: asker.cancel()
            }
            AccentButton {
                text: qsTr("Ask")
                enabled: !sheet.busy && question.text.trim() !== ""
                onClicked: sheet.send()
            }
        }
    }
}
