import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic
import FocusUi

// What your computer day looked like: time per hour by category, the apps you used, and how deep you worked.
Item {
    id: root
    property bool active: true

    opacity: active ? 1 : 0
    visible: opacity > 0.001
    Behavior on opacity { NumberAnimation { duration: Theme.normal; easing.type: Easing.OutCubic } }
    transform: Translate { y: root.active ? 0 : -24; Behavior on y { NumberAnimation { duration: 400; easing.type: Easing.OutCubic } } }
    onActiveChanged: if (active) backend.refreshActivity()

    readonly property var d: backend.activityDay
    // Which app row, and which page inside it, is open. Kept here and not in the rows because the list is rebuilt
    // every half minute as the numbers change: a row that remembered it itself would close under the user's finger.
    property string openKey: ""
    property string openPage: ""
    // used by the self-test to show an opened row, and a page inside it
    function expandApp(index) { var item = appList.itemAtIndex(index); if (item) root.openKey = item.key }
    function expandPage(index, title) {
        var item = appList.itemAtIndex(index)
        if (!item) return
        root.openKey = item.key
        root.openPage = item.key + "/" + title
    }
    property bool confirmDelete: false

    // 35070 -> "35k", 2204 -> "2.2k": the cards are narrow
    function compact(n) {
        n = n || 0
        return n >= 10000 ? Math.round(n / 1000) + "k" : n >= 1000 ? (n / 1000).toFixed(1) + "k" : n.toString()
    }
    function labelFor(key) { return key === "focus" ? "Focus" : key === "distraction" ? "Distraction" : key === "ai" ? "AI" : "Other" }
    function minutesText(v) {
        v = v || 0
        return v >= 60 ? Math.floor(v / 60) + "h " + Math.round(v % 60) + "m" : Math.round(v) + "m"
    }
    readonly property var order: ["focus", "ai", "neutral", "distraction", "away"]  // bottom to top in each bar
    readonly property var labels: ({ focus: "Focus", ai: "AI", neutral: "Other", distraction: "Distraction", away: "Away" })
    readonly property real maxHourMinutes: 60

    Timer { id: confirmTimer; interval: 3000; onTriggered: root.confirmDelete = false }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: 36
        anchors.rightMargin: 36
        anchors.topMargin: 6
        anchors.bottomMargin: 24
        spacing: 18

        // ---- headline numbers ------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            spacing: 18
            StatCard {
                Layout.fillWidth: true; Layout.preferredHeight: 124
                title: "Active at the computer"; tint: Theme.cFocus
                value: root.d.activeMinutes !== undefined ? root.d.activeMinutes : 0
                formatter: function (v) { return root.minutesText(v) }
                sub: root.d.firstText ? "From " + root.d.firstText + " to " + root.d.lastText : "No activity yet today"
            }
            StatCard {
                Layout.fillWidth: true; Layout.preferredHeight: 124; enterDelay: 90
                title: "Longest focus block"; tint: Theme.accent
                value: root.d.longestFocus !== undefined ? root.d.longestFocus : 0
                formatter: function (v) { return root.minutesText(v) }
                sub: "Short glances do not break it"
            }
            StatCard {
                Layout.fillWidth: true; Layout.preferredHeight: 124; enterDelay: 180
                title: "App switches per hour"; tint: Theme.warn
                value: root.d.switchesPerHour !== undefined ? root.d.switchesPerHour : 0
                formatter: function (v) { return v.toFixed(1) }
                sub: (root.d.switches !== undefined ? root.d.switches : 0) + " switches today"
            }
            StatCard {
                Layout.fillWidth: true; Layout.preferredHeight: 124; enterDelay: 270
                title: "Time in AI tools"; tint: Theme.cAi
                value: root.d.aiMinutes !== undefined ? root.d.aiMinutes : 0
                formatter: function (v) { return root.minutesText(v) }
                sub: root.minutesText(root.d.distractionMinutes) + " in distractions"
            }
            StatCard {
                // How much of the focus time had real keyboard or mouse input: "VS Code was open" vs "I was working in it".
                Layout.fillWidth: true; Layout.preferredHeight: 124; enterDelay: 360
                title: "Hands-on focus"; tint: Theme.good
                value: root.d.handsOnFocusPercent !== undefined ? root.d.handsOnFocusPercent : 0
                formatter: function (v) { return root.d.hasEngagement ? Math.round(v) + "%" : "–" }
                sub: !root.d.hasEngagement ? "Not recorded for this day"
                     : root.d.hasInputCounts ? root.compact(root.d.keys) + " keys · " + root.compact(root.d.scrolls) + " scrolls"
                     : "of focus time had input"
            }
        }

        // ---- stretches that looked like doom-scrolling or tab-hopping, only when there are some ----------
        Txt {
            readonly property var runs: root.d.restless !== undefined ? root.d.restless : []
            function describe(r) {
                var where = (r.app !== "" ? " in " + r.app : "")
                return r.kind === "scrolling"
                    ? "scrolling " + r.start + "–" + r.end + where + " (" + r.minutes + " min" + (r.scrolls > 0 ? ", " + root.compact(r.scrolls) + " scrolls" : "") + ")"
                    : "hopping between windows " + r.start + "–" + r.end + " (" + r.minutes + " min, " + r.switches + " changes)"
            }
            Layout.fillWidth: true
            visible: runs.length > 0
            wrapMode: Text.Wrap
            text: runs.length === 0 ? ""   // not shown, but the binding still runs: never look inside an empty list
                  : "Worth a look: " + describe(runs[0]) + (runs.length > 1 ? "  ·  and " + describe(runs[1]) : "")
                    + (runs.length > 2 ? "  ·  +" + (runs.length - 2) + " more" : "")
            color: Theme.warn; size: 13
        }

        // ---- pages the local model has a suggestion for, only when there are some ----------------------
        Txt {
            Layout.fillWidth: true
            visible: root.d.suggestionCount !== undefined && root.d.suggestionCount > 0
            text: root.d.suggestionCount + (root.d.suggestionCount === 1 ? " page has" : " pages have") + " a suggested label  ·  open an app below to review. Nothing changes until you accept."
            color: Theme.accent; size: 13
        }

        // ---- the day, hour by hour, and the apps ---------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 18

            Card {
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.preferredWidth: 3
                hoverable: false; enterDelay: 360
                Txt { id: dayTitle; text: "Your day, hour by hour"; strong: true; size: 16 }

                Txt {
                    anchors.centerIn: parent
                    visible: !(root.d.activeMinutes > 0)
                    width: parent.width - 80; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
                    text: backend.trackingEnabled ? "Nothing recorded yet today. Keep Focus running in the tray and this fills in as you work."
                                                  : "Tracking is paused. Turn it on below to record your day."
                    dim: true; size: 14
                }

                Row {
                    id: hourRow
                    anchors.left: parent.left; anchors.right: parent.right
                    anchors.top: dayTitle.bottom; anchors.topMargin: 14
                    anchors.bottom: legend.top; anchors.bottomMargin: 10
                    spacing: 5
                    Repeater {
                        model: root.d.hours !== undefined ? root.d.hours : []
                        delegate: Item {
                            id: col
                            required property var modelData
                            required property int index
                            property bool ready: false
                            width: (hourRow.width - hourRow.spacing * 23) / 24
                            height: hourRow.height
                            Timer { interval: 250 + col.index * 35; running: true; onTriggered: col.ready = true }
                            readonly property real barArea: height - 20

                            // the bars are stacked: focus at the bottom, then AI, other, distraction, away
                            Column {
                                anchors.bottom: label.top; anchors.bottomMargin: 4
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: parent.width
                                spacing: 0
                                Repeater {
                                    model: root.order.slice().reverse()   // Column stacks top-down, so list the top segment first
                                    delegate: Rectangle {
                                        required property string modelData
                                        width: parent.width
                                        radius: 3
                                        color: Theme.categoryColor(modelData === "ai" ? "ai" : modelData)
                                        height: col.ready ? Math.max(0, col.modelData[modelData] / root.maxHourMinutes * col.barArea) : 0
                                        Behavior on height { NumberAnimation { duration: 800; easing.type: Easing.OutCubic } }
                                    }
                                }
                            }
                            Txt {
                                id: label
                                anchors.horizontalCenter: parent.horizontalCenter
                                anchors.bottom: parent.bottom
                                text: col.index % 3 === 0 ? (col.index < 10 ? "0" + col.index : col.index) : ""
                                size: 11; dim: true
                            }
                        }
                    }
                }
                Row {
                    id: legend
                    anchors.bottom: parent.bottom
                    spacing: 16
                    Repeater {
                        model: root.order
                        delegate: Row {
                            required property string modelData
                            spacing: 6
                            Rectangle { anchors.verticalCenter: parent.verticalCenter; width: 10; height: 10; radius: 5
                                        color: Theme.categoryColor(modelData) }
                            Txt { text: root.labels[modelData]; dim: true; size: 12 }
                        }
                    }
                }
            }

            Card {
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.preferredWidth: 2
                hoverable: false; enterDelay: 450
                Txt { id: appsTitle; text: "Where the time went"; strong: true; size: 16 }
                Txt {
                    anchors.right: parent.right; anchors.verticalCenter: appsTitle.verticalCenter
                    visible: appList.count > 0
                    text: "Click an app to correct it  ·  " + appList.count + (appList.count === 1 ? " app" : " apps"); dim: true; size: 12
                }

                // A scrolling list: with dozens of apps it never spills out of its card.
                ListView {
                    id: appList
                    anchors.top: appsTitle.bottom; anchors.topMargin: 12
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left; anchors.right: parent.right
                    clip: true
                    spacing: 6
                    boundsBehavior: Flickable.StopAtBounds
                    model: root.d.apps !== undefined ? root.d.apps : []

                    ScrollBar.vertical: ScrollBar {
                        policy: ScrollBar.AsNeeded
                        implicitWidth: 8
                        contentItem: Rectangle {
                            implicitWidth: 6; radius: 3
                            color: Theme.textDim
                            opacity: parent.active || parent.pressed ? 0.8 : 0.35
                            Behavior on opacity { NumberAnimation { duration: Theme.normal } }
                        }
                        background: Item {}
                    }

                    delegate: Item {
                        id: appRow
                        required property var modelData
                        required property int index
                        property bool ready: false
                        readonly property string key: modelData.name + "/" + modelData.category
                        readonly property bool open: root.openKey === key
                        readonly property bool editable: !modelData.private
                        // The pages of this app that earned a place. Reading root.d makes it refresh with the numbers.
                        // Only this row's label: "chrome (AI)" lists the AI pages, "chrome (distraction)" the distracting ones.
                        property var pages: {
                            root.d
                            if (!open) return []
                            return backend.titlesFor(modelData.name).filter(function (p) { return p.category === modelData.category })
                        }
                        width: ListView.view.width - 14   // leave room for the scrollbar
                        height: open ? 84 + pagesBlock.height : 38
                        // Once a row (or a page inside it) has finished opening, bring it into view: its buttons are at the bottom.
                        Timer { id: revealTimer; interval: 320; onTriggered: appList.positionViewAtIndex(appRow.index, ListView.Beginning) }
                        onOpenChanged: if (open) revealTimer.restart()
                        Connections { target: root; function onOpenPageChanged() { if (appRow.open && root.openPage !== "") revealTimer.restart() } }
                        Behavior on height { NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
                        clip: true
                        // rows grow in one after another, but never wait long: only the first dozen are staggered
                        Timer { interval: 300 + Math.min(appRow.index, 12) * 60; running: true; onTriggered: appRow.ready = true }
                        Rectangle { x: 0; y: 6; width: 10; height: 10; radius: 5
                                    color: Theme.categoryColor(appRow.modelData.category) }
                        Txt { x: 20; width: parent.width - 20 - mins.width - 8; text: appRow.modelData.app; size: 14; elide: Text.ElideRight }
                        Txt { id: mins; anchors.right: parent.right; text: root.minutesText(appRow.modelData.minutes); dim: true; size: 13 }
                        Txt { visible: appRow.modelData.rule !== ""; anchors.right: mins.left; anchors.rightMargin: 8
                              text: "corrected"; size: 11; color: Theme.accent }
                        MouseArea { x: 0; y: 0; width: parent.width; height: 38; enabled: appRow.editable
                                    cursorShape: Qt.PointingHandCursor; onClicked: root.openKey = appRow.open ? "" : appRow.key }

                        // "This app is ..." choices, shown when the row is opened
                        Row {
                            x: 20; y: 46; spacing: 6; opacity: appRow.open ? 1 : 0
                            Behavior on opacity { NumberAnimation { duration: 200 } }
                            Repeater {
                                model: [{ key: "focus", label: "Focus" }, { key: "neutral", label: "Other" },
                                        { key: "distraction", label: "Distraction" }, { key: "ai", label: "AI" }]
                                delegate: Rectangle {
                                    id: pick
                                    required property var modelData
                                    readonly property bool current: appRow.modelData.category === modelData.key
                                    height: 26; width: pickText.implicitWidth + 22; radius: 13
                                    color: current ? Qt.alpha(Theme.categoryColor(modelData.key), 0.25) : "transparent"
                                    border.width: 1; border.color: current ? Theme.categoryColor(modelData.key) : Theme.border
                                    Txt { id: pickText; anchors.centerIn: parent; text: pick.modelData.label; size: 12; strong: true
                                          color: pick.current ? Theme.categoryColor(pick.modelData.key) : Theme.textDim }
                                    MouseArea { anchors.fill: parent; enabled: appRow.open; cursorShape: Qt.PointingHandCursor
                                                onClicked: backend.setAppCategory(appRow.modelData.name, pick.modelData.key) }
                                }
                            }
                            Rectangle {
                                visible: appRow.modelData.rule !== ""
                                height: 26; width: resetText.implicitWidth + 22; radius: 13
                                color: "transparent"; border.width: 1; border.color: Theme.border
                                Txt { id: resetText; anchors.centerIn: parent; text: "Reset"; size: 12; dim: true }
                                MouseArea { anchors.fill: parent; enabled: appRow.open; cursorShape: Qt.PointingHandCursor
                                            onClicked: backend.setAppCategory(appRow.modelData.name, "") }
                            }
                        }
                        // Pages inside this app: only the ones that had a minute of your time, and only at the highest level.
                        Column {
                            id: pagesBlock
                            x: 20; y: 84
                            width: parent.width - 20
                            spacing: 2
                            visible: appRow.pages.length > 0
                            height: visible ? implicitHeight : 0
                            Txt { text: "Pages  ·  click one to correct it"; dim: true; size: 11; bottomPadding: 4 }
                            Repeater {
                                model: appRow.pages
                                delegate: Item {
                                    id: pageRow
                                    required property var modelData
                                    readonly property string pkey: appRow.key + "/" + modelData.title
                                    readonly property bool open: root.openPage === pkey
                                    readonly property bool hasSuggestion: modelData.suggested !== undefined && modelData.suggested !== ""
                                    width: pagesBlock.width
                                    height: open ? (hasSuggestion ? 96 : 64) : 26
                                    Behavior on height { NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
                                    clip: true
                                    Rectangle { x: 0; y: 8; width: 8; height: 8; radius: 4; color: Theme.categoryColor(pageRow.modelData.category) }
                                    Txt { x: 16; width: parent.width - 16 - pageMins.width - 8; text: pageRow.modelData.title; size: 12; elide: Text.ElideRight }
                                    Txt { id: pageMins; anchors.right: parent.right; text: root.minutesText(pageRow.modelData.minutes); dim: true; size: 12 }
                                    Txt { visible: pageRow.modelData.corrected !== ""; anchors.right: pageMins.left; anchors.rightMargin: 8
                                          text: "corrected"; size: 10; color: Theme.accent }
                                    Txt { visible: pageRow.hasSuggestion && pageRow.modelData.corrected === ""; anchors.right: pageMins.left; anchors.rightMargin: 8
                                          text: "suggested"; size: 10; color: Theme.accent }
                                    // What the local model thinks, when it disagrees. Nothing has changed until you take it.
                                    Row {
                                        visible: pageRow.hasSuggestion
                                        x: 16; y: 30; spacing: 8; opacity: pageRow.open ? 1 : 0
                                        Behavior on opacity { NumberAnimation { duration: 160 } }
                                        Txt { anchors.verticalCenter: parent.verticalCenter; size: 11; color: Theme.accent
                                              text: "Suggested: " + root.labelFor(pageRow.modelData.suggested)
                                                    + (pageRow.modelData.suggestedConfidence >= 0.85 ? "  (pretty sure)" : "  (fairly sure)") }
                                        Rectangle {
                                            height: 24; width: acceptText.implicitWidth + 18; radius: 12
                                            color: Qt.alpha(Theme.accent, 0.22); border.width: 1; border.color: Theme.accent
                                            Txt { id: acceptText; anchors.centerIn: parent; text: "Accept"; size: 11; strong: true; color: Theme.accent }
                                            MouseArea { anchors.fill: parent; enabled: pageRow.open; cursorShape: Qt.PointingHandCursor
                                                        onClicked: backend.acceptSuggestion(appRow.modelData.name, pageRow.modelData.title) }
                                        }
                                        Rectangle {
                                            height: 24; width: ignoreText.implicitWidth + 18; radius: 12
                                            color: "transparent"; border.width: 1; border.color: Theme.border
                                            Txt { id: ignoreText; anchors.centerIn: parent; text: "Ignore"; size: 11; dim: true }
                                            MouseArea { anchors.fill: parent; enabled: pageRow.open; cursorShape: Qt.PointingHandCursor
                                                        onClicked: backend.dismissSuggestion(appRow.modelData.name, pageRow.modelData.title) }
                                        }
                                    }
                                    MouseArea { x: 0; y: 0; width: parent.width; height: 26; cursorShape: Qt.PointingHandCursor
                                                onClicked: root.openPage = pageRow.open ? "" : pageRow.pkey }
                                    Row {
                                        x: 16; y: pageRow.hasSuggestion ? 62 : 32; spacing: 5; opacity: pageRow.open ? 1 : 0
                                        Behavior on opacity { NumberAnimation { duration: 160 } }
                                        Repeater {
                                            model: [{ key: "focus", label: "Focus" }, { key: "neutral", label: "Other" },
                                                    { key: "distraction", label: "Distraction" }, { key: "ai", label: "AI" }]
                                            delegate: Rectangle {
                                                id: pagePick
                                                required property var modelData
                                                readonly property bool current: pageRow.modelData.category === modelData.key
                                                height: 24; width: pagePickText.implicitWidth + 18; radius: 12
                                                color: current ? Qt.alpha(Theme.categoryColor(modelData.key), 0.25) : "transparent"
                                                border.width: 1; border.color: current ? Theme.categoryColor(modelData.key) : Theme.border
                                                Txt { id: pagePickText; anchors.centerIn: parent; text: pagePick.modelData.label; size: 11; strong: true
                                                      color: pagePick.current ? Theme.categoryColor(pagePick.modelData.key) : Theme.textDim }
                                                MouseArea { anchors.fill: parent; enabled: pageRow.open; cursorShape: Qt.PointingHandCursor
                                                            onClicked: backend.setTitleCategory(appRow.modelData.name, pageRow.modelData.title, pagePick.modelData.key) }
                                            }
                                        }
                                        Rectangle {
                                            visible: pageRow.modelData.corrected !== ""
                                            height: 24; width: pageResetText.implicitWidth + 18; radius: 12
                                            color: "transparent"; border.width: 1; border.color: Theme.border
                                            Txt { id: pageResetText; anchors.centerIn: parent; text: "Reset"; size: 11; dim: true }
                                            MouseArea { anchors.fill: parent; enabled: pageRow.open; cursorShape: Qt.PointingHandCursor
                                                        onClicked: backend.setTitleCategory(appRow.modelData.name, pageRow.modelData.title, "") }
                                        }
                                    }
                                }
                            }
                        }
                        Rectangle {
                            x: 20; y: 26; height: 4; radius: 2; color: Qt.alpha(Theme.categoryColor(appRow.modelData.category), 0.85)
                            width: appRow.ready ? (parent.width - 20) * appRow.modelData.share : 0
                            Behavior on width { NumberAnimation { duration: 700; easing.type: Easing.OutCubic } }
                        }
                    }
                }
            }
        }

        // ---- privacy and control ------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            Txt {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: (!backend.trackingEnabled ? "Tracking is paused. "
                       : backend.trackingMode === "detailed" ? "Tracking: full detail plus scroll, key and click counts. "
                       : backend.trackingMode === "work" ? "Tracking: full detail (app names). "
                       : backend.trackingMode === "private" ? "Tracking: category only right now, no app names. "
                       : "Tracking is off right now by your schedule. ")
                      + (backend.trackingMode === "detailed"
                         ? "Everything stays on this computer. Titles of pages you spend a minute or more on are kept for " + backend.trackingPolicy.titleRetentionDays
                           + " days (and go when you delete today's data). Typed text is never stored."
                         : "Everything stays on this computer. Window titles and typed text are never stored.")
                dim: true; size: 12
            }
            PillButton {
                text: backend.trackingEnabled ? "Pause tracking" : "Resume tracking"
                onClicked: backend.setTrackingEnabled(!backend.trackingEnabled)
            }
            PillButton {
                danger: true
                text: root.confirmDelete ? "Click again to delete" : "Delete today's data"
                onClicked: {
                    if (root.confirmDelete) { backend.clearTodayActivity(); root.confirmDelete = false }
                    else { root.confirmDelete = true; confirmTimer.restart() }
                }
            }
        }
    }
}
