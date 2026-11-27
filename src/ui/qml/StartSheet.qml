import QtQuick
import QtQuick.Controls.Basic
import FocusUi

// The "contract" for a session: what, how you will start on your own, how long, and what you plan for AI.
Sheet {
    id: root
    panelWidth: 560
    property bool unlimited: false
    property int budget: 3
    property string aiMode: "assisted"  // solo | assisted | throughout: what you PLAN for AI in this session
    readonly property var aiModes: [{ key: "solo", label: "Solo" }, { key: "assisted", label: "AI when stuck" },
                                    { key: "throughout", label: "AI throughout" }]
    property string error: ""
    property int taskId: 0  // the planned task this session works on (0 = none)
    onDismissed: open = false

    // However a session starts (this sheet, the tray, a test), the sheet must get out of the way.
    Connections {
        target: backend
        function onChanged() { if (backend.phase !== "idle") root.open = false }
    }

    // Open the sheet with a planned task already filled in.
    function openFor(id, title, estimateMinutes) {
        reset()
        taskId = id
        // A task can say what you plan for AI ("no AI for this one"); the session starts from that plan.
        for (var i = 0; i < backend.tasks.length; ++i) {
            if (backend.tasks[i].taskId === id) aiMode = backend.tasks[i].aiMode
        }
        goal.text = title
        length.value = Math.max(5, Math.min(120, Math.round(estimateMinutes / 5) * 5))
        open = true
    }

    function reset() {
        taskId = 0
        aiMode = "assisted"
        goal.text = ""
        approach.text = ""
        tag.text = ""
        mood.value = 3
        energy.value = 3
        error = ""
    }

    Column {
        width: parent.width
        spacing: 12

        Txt { text: "Start a session"; size: 24; strong: true }
        Txt { visible: root.taskId > 0; text: "Working on a planned task. Its time is added to the plan."; dim: true; size: 12 }

        Txt { text: "What will you get done?"; dim: true; size: 13 }
        Field { id: goal; width: parent.width; placeholderText: "Be specific, e.g. finish the login endpoint" }

        Row {
            spacing: 8
            Txt { anchors.verticalCenter: parent.verticalCenter; width: 70 - 8; text: "AI plan"; dim: true; size: 13 }
            Repeater {
                model: root.aiModes
                delegate: PillButton {
                    required property var modelData
                    text: modelData.label
                    primary: root.aiMode === modelData.key
                    onClicked: root.aiMode = modelData.key
                }
            }
        }
        Txt {
            width: parent.width; wrapMode: Text.Wrap; dim: true; size: 12
            text: root.aiMode === "solo" ? "No AI planned. If you reach for it anyway, you will be told, and it is noted."
                : root.aiMode === "throughout" ? "AI is part of how this session works: no budget and no nudges. Visits are still recorded."
                : "Work on your own first, and ask AI when you are really stuck, within a budget."
        }

        Txt { text: root.aiMode === "throughout" ? "How will you use AI, and what will you do yourself?"
                                                  : "What will you try on your own first, before asking AI?"; dim: true; size: 13 }
        Field { id: approach; width: parent.width
                placeholderText: root.aiMode === "throughout" ? "e.g. AI drafts, I review and decide every change"
                                                              : "e.g. read the error, reproduce it, check the docs" }

        Row {
            spacing: 16
            Txt { anchors.verticalCenter: parent.verticalCenter; width: 70; text: "Length"; dim: true; size: 13 }
            Slider {
                id: length
                anchors.verticalCenter: parent.verticalCenter
                width: 300
                from: 5; to: 120; stepSize: 5; value: 25
                background: Rectangle {
                    x: length.leftPadding; y: length.topPadding + length.availableHeight / 2 - height / 2
                    width: length.availableWidth; height: 6; radius: 3; color: Theme.surfaceHi
                    Rectangle { width: length.visualPosition * parent.width; height: parent.height; radius: 3; color: Theme.accent }
                }
                handle: Rectangle {
                    x: length.leftPadding + length.visualPosition * (length.availableWidth - width)
                    y: length.topPadding + length.availableHeight / 2 - height / 2
                    width: 22; height: 22; radius: 11; color: "white"
                    border.width: 3; border.color: Theme.accent
                    scale: length.pressed ? 1.2 : 1.0
                    Behavior on scale { NumberAnimation { duration: Theme.fast } }
                }
            }
            Txt { anchors.verticalCenter: parent.verticalCenter; text: length.value + " min"; strong: true; size: 14 }
        }

        Row {
            visible: root.aiMode === "assisted"   // Solo has no budget, and Throughout has no limit
            spacing: 12
            Txt { anchors.verticalCenter: parent.verticalCenter; width: 70 + 4; text: "AI budget"; dim: true; size: 13 }
            PillButton { text: "−"; enabled: !root.unlimited && root.budget > 0; onClicked: root.budget-- }
            Txt {
                anchors.verticalCenter: parent.verticalCenter
                width: 64; horizontalAlignment: Text.AlignHCenter
                text: root.unlimited ? "no limit" : root.budget + (root.budget === 1 ? " visit" : " visits")
                strong: true; size: 14
            }
            PillButton { text: "+"; enabled: !root.unlimited && root.budget < 20; onClicked: root.budget++ }
            PillButton { text: root.unlimited ? "Set a limit" : "No limit"; onClicked: root.unlimited = !root.unlimited }
        }

        Row {
            spacing: 24
            Column {
                spacing: 6
                Txt { text: "Mood right now"; dim: true; size: 13 }
                MoodPicker { id: mood; size: 38 }
            }
            Column {
                spacing: 6
                Txt { text: "Energy"; dim: true; size: 13 }
                MoodPicker { id: energy; size: 38 }
            }
        }
        Field { id: tag; width: parent.width; placeholderText: "One word for the feeling (optional): anxious, bored, stuck..." }

        Txt { visible: root.error !== ""; text: root.error; color: Theme.bad; size: 13 }

        Row {
            anchors.right: parent.right
            spacing: 10
            PillButton { text: "Cancel"; onClicked: root.open = false }
            PillButton {
                primary: true
                text: "Start focusing"
                enabled: goal.text.trim() !== "" && approach.text.trim() !== ""
                onClicked: {
                    var ok = backend.startSession(goal.text, approach.text, length.value,
                                                  root.unlimited ? -1 : root.budget, root.aiMode, mood.value, energy.value, tag.text, root.taskId)
                    if (ok) { root.open = false; root.reset() }
                    else root.error = "Could not start. A session may already be running."
                }
            }
        }
    }
}
