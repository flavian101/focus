import QtQuick
import FocusUi

// Appearance, a few words about you, and how much detail tracking keeps (and when).
Sheet {
    id: root
    panelWidth: 600
    onDismissed: open = false

    // working copy of the schedule, applied on Save
    property int daysMask: 31
    property int startMinute: 540
    property int endMinute: 1020
    property string workMode: "work"
    property string otherMode: "private"
    property string error: ""
    property int titleDays: 30  // how long saved window titles are kept
    property bool keepLoaded: false  // local model: stay in memory, or load when needed
    property int idleMinutes: 5      // ...and free it after this long unused
    property int gpuLayers: 0        // 0 = CPU and RAM, 999 = as much as fits on the GPU (VRAM)

    function clock(minute) {
        var h = Math.floor(minute / 60), m = minute % 60
        return (h < 10 ? "0" : "") + h + ":" + (m < 10 ? "0" : "") + m
    }
    function load() {
        var p = backend.trackingPolicy
        daysMask = p.daysMask !== undefined ? p.daysMask : 31
        startMinute = p.startMinute !== undefined ? p.startMinute : 540
        endMinute = p.endMinute !== undefined ? p.endMinute : 1020
        workMode = p.workMode || "work"
        otherMode = p.otherMode || "private"
        titleDays = p.titleRetentionDays !== undefined ? p.titleRetentionDays : 30
        titleAppsField.text = p.titleExcludedApps || ""
        roleField.text = backend.profile.role || ""
        purposeField.text = backend.profile.purpose || ""
        var ms = backend.modelSettings
        modelPathField.text = ms.path || ""
        keepLoaded = ms.keepLoaded === true
        idleMinutes = ms.idleMinutes !== undefined ? ms.idleMinutes : 5
        gpuLayers = ms.gpuLayers !== undefined ? ms.gpuLayers : 0
        error = ""
    }
    onOpenChanged: if (open) load()

    readonly property var dayNames: ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"]
    readonly property var modes: [{ key: "detailed", label: "Full + counts" }, { key: "work", label: "Full detail" }, { key: "private", label: "Category only" }, { key: "off", label: "Off" }]

    Column {
        width: parent.width
        spacing: 12

        Txt { text: "Settings"; size: 24; strong: true }

        // ---- appearance ------------------------------------------------------------------
        Row {
            spacing: 10
            Txt { anchors.verticalCenter: parent.verticalCenter; width: 92; text: "Appearance"; dim: true; size: 13 }
            Repeater {
                model: ["#7C5CFF", "#3B82F6", "#14B8A6", "#F59E0B", "#F43F5E", "#A3E635"]
                delegate: Item {
                    required property string modelData
                    width: 28; height: 28
                    anchors.verticalCenter: parent.verticalCenter
                    scale: swatchArea.containsMouse ? 1.18 : 1.0
                    Behavior on scale { NumberAnimation { duration: Theme.fast } }
                    Rectangle {
                        anchors.fill: parent; radius: 14; color: modelData
                        border.width: backend.accent.toLowerCase() === modelData.toLowerCase() ? 3 : 0
                        border.color: Theme.text
                    }
                    MouseArea { id: swatchArea; anchors.fill: parent; hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor; onClicked: backend.accent = modelData }
                }
            }
            PillButton { implicitHeight: 34; text: backend.darkMode ? "Light theme" : "Dark theme"; onClicked: backend.darkMode = !backend.darkMode }
        }

        // ---- about you -------------------------------------------------------------------
        Txt { text: "About you"; strong: true; size: 15 }
        Field { id: roleField; width: parent.width; placeholderText: "Your role, e.g. software engineering intern" }
        Field { id: purposeField; width: parent.width; placeholderText: "What is this computer for? e.g. mostly coding; the browser is for docs" }

        // ---- tracking ------------------------------------------------------------------------
        Txt { text: "Tracking"; strong: true; size: 15 }
        Txt { text: "Work days"; dim: true; size: 13 }
        Row {
            spacing: 8
            Repeater {
                model: 7
                delegate: Rectangle {
                    id: dayChip
                    required property int index
                    readonly property bool on: (root.daysMask & (1 << index)) !== 0
                    width: 54; height: 32; radius: 16
                    color: on ? Qt.alpha(Theme.accent, 0.2) : "transparent"
                    border.width: 1; border.color: on ? Theme.accent : Theme.border
                    Behavior on color { ColorAnimation { duration: Theme.fast } }
                    Behavior on border.color { ColorAnimation { duration: Theme.fast } }
                    Txt { anchors.centerIn: parent; text: root.dayNames[index]; size: 13; strong: true
                          color: dayChip.on ? Theme.accent : Theme.textDim }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                                onClicked: root.daysMask = root.daysMask ^ (1 << dayChip.index) }
                }
            }
        }
        Row {
            spacing: 10
            Txt { anchors.verticalCenter: parent.verticalCenter; width: 92; text: "Work hours"; dim: true; size: 13 }
            PillButton { implicitHeight: 32; text: "−"; enabled: root.startMinute >= 30; onClicked: root.startMinute -= 30 }
            Txt { anchors.verticalCenter: parent.verticalCenter; width: 46; horizontalAlignment: Text.AlignHCenter; text: root.clock(root.startMinute); strong: true; size: 14 }
            PillButton { implicitHeight: 32; text: "+"; enabled: root.startMinute + 30 < root.endMinute; onClicked: root.startMinute += 30 }
            Txt { anchors.verticalCenter: parent.verticalCenter; text: "to"; dim: true; size: 13 }
            PillButton { implicitHeight: 32; text: "−"; enabled: root.endMinute - 30 > root.startMinute; onClicked: root.endMinute -= 30 }
            Txt { anchors.verticalCenter: parent.verticalCenter; width: 46; horizontalAlignment: Text.AlignHCenter; text: root.clock(root.endMinute); strong: true; size: 14 }
            PillButton { implicitHeight: 32; text: "+"; enabled: root.endMinute + 30 <= 1440; onClicked: root.endMinute += 30 }
        }

        Repeater {
            model: [{ label: "During work hours", prop: "workMode" }, { label: "Outside work hours", prop: "otherMode" }]
            delegate: Row {
                id: modeRow
                required property var modelData
                spacing: 8
                Txt { anchors.verticalCenter: parent.verticalCenter; width: 130; text: modeRow.modelData.label; dim: true; size: 13 }
                Repeater {
                    model: root.modes
                    delegate: Rectangle {
                        id: modeChip
                        required property var modelData
                        readonly property bool selected: root[modeRow.modelData.prop] === modelData.key
                        height: 32; width: modeLabel.implicitWidth + 28; radius: 16
                        color: selected ? Qt.alpha(Theme.accent, 0.2) : "transparent"
                        border.width: 1; border.color: selected ? Theme.accent : Theme.border
                        Behavior on color { ColorAnimation { duration: Theme.fast } }
                        Behavior on border.color { ColorAnimation { duration: Theme.fast } }
                        Txt { id: modeLabel; anchors.centerIn: parent; text: modeChip.modelData.label; size: 13; strong: true
                              color: modeChip.selected ? Theme.accent : Theme.textDim }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                                    onClicked: root[modeRow.modelData.prop] = modeChip.modelData.key }
                    }
                }
            }
        }
        Txt {
            width: parent.width; wrapMode: Text.Wrap; size: 12; dim: true
            text: "Full detail keeps the app name (code, chrome). Category only keeps just \"40 minutes of distraction\", never which app. Full + counts also counts scrolls, key presses and clicks, as plain numbers (never which keys, never what you type) and keeps the titles of pages you spend a minute or more on. Every level except Off also notes how much of the time you were at the keyboard or mouse. Everything stays on this computer, and typed text is never stored."
        }

        // ---- window titles ---------------------------------------------------------------
        Txt { text: "Window titles"; strong: true; size: 15 }
        Row {
            spacing: 8
            Txt { anchors.verticalCenter: parent.verticalCenter; width: 130; text: "Keep titles for"; dim: true; size: 13 }
            Repeater {
                model: [{ days: 7, label: "7 days" }, { days: 30, label: "30 days" }, { days: 90, label: "90 days" }]
                delegate: Rectangle {
                    id: keepChip
                    required property var modelData
                    readonly property bool selected: root.titleDays === modelData.days
                    height: 32; width: keepLabel.implicitWidth + 28; radius: 16
                    color: selected ? Qt.alpha(Theme.accent, 0.2) : "transparent"
                    border.width: 1; border.color: selected ? Theme.accent : Theme.border
                    Behavior on color { ColorAnimation { duration: Theme.fast } }
                    Behavior on border.color { ColorAnimation { duration: Theme.fast } }
                    Txt { id: keepLabel; anchors.centerIn: parent; text: keepChip.modelData.label; size: 13; strong: true
                          color: keepChip.selected ? Theme.accent : Theme.textDim }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.titleDays = keepChip.modelData.days }
                }
            }
        }
        Field { id: titleAppsField; width: parent.width; placeholderText: "Never record titles for these apps, e.g. notepad, whatsapp" }
        Txt {
            width: parent.width; wrapMode: Text.Wrap; size: 12; dim: true
            text: "Titles are only kept at Full + counts, and only for pages you spend a minute or more on. Private browser windows, password managers and the apps above are always left out. Adding an app also deletes its saved titles. Deleting today's data deletes today's titles too."
        }
        Txt {
            width: parent.width; wrapMode: Text.Wrap; size: 12; dim: true
            text: "Local model: " + backend.modelStatus + ". A model that runs on this computer can suggest a label for a page you spend time on. It only suggests: nothing changes until you accept, nothing is sent anywhere, and it waits until a focus session is over."
        }

        Row {
            width: parent.width; spacing: 8
            Field { id: modelPathField; width: parent.width - browseButton.width - 8
                    placeholderText: "Path to a .gguf model file (none by default)" }
            PillButton { id: browseButton; implicitHeight: 44; text: "Browse"
                         onClicked: { var f = backend.chooseModelFile(); if (f !== "") modelPathField.text = f } }
        }
        Row {
            spacing: 8
            Txt { anchors.verticalCenter: parent.verticalCenter; width: 130; text: "Model in memory"; dim: true; size: 13 }
            Repeater {
                model: [{ keep: false, label: "Load when needed" }, { keep: true, label: "Keep loaded" }]
                delegate: Rectangle {
                    id: keepModelChip
                    required property var modelData
                    readonly property bool selected: root.keepLoaded === modelData.keep
                    height: 32; width: keepModelLabel.implicitWidth + 28; radius: 16
                    color: selected ? Qt.alpha(Theme.accent, 0.2) : "transparent"
                    border.width: 1; border.color: selected ? Theme.accent : Theme.border
                    Behavior on color { ColorAnimation { duration: Theme.fast } }
                    Behavior on border.color { ColorAnimation { duration: Theme.fast } }
                    Txt { id: keepModelLabel; anchors.centerIn: parent; text: keepModelChip.modelData.label; size: 13; strong: true
                          color: keepModelChip.selected ? Theme.accent : Theme.textDim }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.keepLoaded = keepModelChip.modelData.keep }
                }
            }
        }
        Row {
            visible: !root.keepLoaded
            spacing: 8
            Txt { anchors.verticalCenter: parent.verticalCenter; width: 130; text: "Free it after"; dim: true; size: 13 }
            Repeater {
                model: [{ minutes: 2, label: "2 min" }, { minutes: 5, label: "5 min" }, { minutes: 15, label: "15 min" }, { minutes: 60, label: "1 hour" }]
                delegate: Rectangle {
                    id: idleChip
                    required property var modelData
                    readonly property bool selected: root.idleMinutes === modelData.minutes
                    height: 32; width: idleLabel.implicitWidth + 28; radius: 16
                    color: selected ? Qt.alpha(Theme.accent, 0.2) : "transparent"
                    border.width: 1; border.color: selected ? Theme.accent : Theme.border
                    Behavior on color { ColorAnimation { duration: Theme.fast } }
                    Behavior on border.color { ColorAnimation { duration: Theme.fast } }
                    Txt { id: idleLabel; anchors.centerIn: parent; text: idleChip.modelData.label; size: 13; strong: true
                          color: idleChip.selected ? Theme.accent : Theme.textDim }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.idleMinutes = idleChip.modelData.minutes }
                }
            }
        }
        Row {
            spacing: 8
            Txt { anchors.verticalCenter: parent.verticalCenter; width: 130; text: "Run on"; dim: true; size: 13 }
            Repeater {
                model: [{ layers: 0, label: "CPU (RAM)" }, { layers: 999, label: "GPU (VRAM)" }]
                delegate: Rectangle {
                    id: gpuChip
                    required property var modelData
                    readonly property bool selected: (root.gpuLayers > 0 ? 999 : 0) === modelData.layers
                    height: 32; width: gpuLabel.implicitWidth + 28; radius: 16
                    color: selected ? Qt.alpha(Theme.accent, 0.2) : "transparent"
                    border.width: 1; border.color: selected ? Theme.accent : Theme.border
                    Behavior on color { ColorAnimation { duration: Theme.fast } }
                    Behavior on border.color { ColorAnimation { duration: Theme.fast } }
                    Txt { id: gpuLabel; anchors.centerIn: parent; text: gpuChip.modelData.label; size: 13; strong: true
                          color: gpuChip.selected ? Theme.accent : Theme.textDim }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.gpuLayers = gpuChip.modelData.layers }
                }
            }
        }
        Txt {
            width: parent.width; wrapMode: Text.Wrap; size: 12; dim: true
            text: "Focus never downloads a model: choose a .gguf file you already have. \"Load when needed\" reads it the first time a page is reviewed and frees the memory after the time above; \"Keep loaded\" holds it until you quit. GPU needs a build of Focus with GPU support and otherwise falls back to the CPU."
        }

        Txt { visible: root.error !== ""; text: root.error; color: Theme.bad; size: 13 }
        Row {
            anchors.right: parent.right
            spacing: 10
            PillButton { text: "Cancel"; onClicked: root.open = false }
            PillButton {
                primary: true
                text: "Save"
                onClicked: {
                    var ok = backend.setTrackingPolicy(root.workMode, root.otherMode, root.daysMask, root.startMinute, root.endMinute)
                    if (!ok) { root.error = "Those work hours do not make sense."; return }
                    backend.setProfile(roleField.text, purposeField.text)
                    backend.setModelSettings(modelPathField.text, root.keepLoaded, root.idleMinutes, root.gpuLayers)
                    backend.setTitleSettings(root.titleDays, titleAppsField.text)
                    root.open = false
                }
            }
        }
    }
}
