import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Controls.Material
import QtQuick.Layouts
import QrHandler 1.0

ApplicationWindow {
    id: window
    property string startupAction: ""
    visible: startupAction !== "scan-screen"
    width: 1000
    height: 700
    minimumWidth: 360
    minimumHeight: 460
    title: qsTr("QR Handler")
    color: theme.background
    Material.theme: (theme.background.r + theme.background.g + theme.background.b) / 3 < 0.55
                    ? Material.Dark : Material.Light
    Material.accent: theme.accent
    Material.foreground: theme.foreground
    Material.roundedScale: theme.radius

    property int page: 0
    property int selectedType: 0
    property bool revealPassword: false
    property string protectedSsid: ""
    readonly property bool savedPasswordRequired: protectedSsid.length > 0 && first.text === protectedSsid
    property bool capturingScreen: false
    readonly property color muted: blend(theme.foreground, 0.67)
    readonly property color panel: blend(theme.foreground, 0.05)
    readonly property color line: blend(theme.foreground, 0.18)
    readonly property color accentWash: blend(theme.accent, 0.14)
    readonly property bool hasQr: backend.qrImage.length > 0
    readonly property bool hasRead: backend.kind.length > 0
    property var recentHistory: []
    readonly property var earlierHistory: recentHistory.filter(value => value !== backend.payload)
    readonly property int historyLimit: Math.max(0, Math.floor((resultColumn.historyRoom - 42) / 42))
    readonly property int formHistoryLimit: narrow ? 0 : Math.max(0, Math.floor(
        (editor.availableHeight - createFields.implicitHeight - editorContents.spacing - 42) / 42))
    readonly property bool inlineHistory: page !== 2 && historyLimit > 0 &&
        (earlierHistory.length > 0 || (!hasRead && !hasQr && recentHistory.length === 0))
    readonly property bool working: backend.busy || capturingScreen
    readonly property bool narrow: width < 730
    readonly property bool compact: height < 650
    readonly property int cardMargin: narrow ? 14 : (compact ? 18 : 24)
    property var cameraPreferences: backend.cameraPreferences
    readonly property bool cameraReady: cameraPreferences.device !== "custom" ||
        cameraPreferences.customPath.trim().length > 0
    readonly property bool dialogOpen: help.visible || expandedQr.visible || cameraSettings.visible || cameraPreviewDialog.visible || savedWifiDialog.visible || historyDialog.visible
    readonly property bool editing: activeFocusItem instanceof TextInput || activeFocusItem instanceof TextEdit
    readonly property var tabs: [qsTr("Scan"), qsTr("Create"), qsTr("Share Wi-Fi")]
    readonly property var types: [
        { key: "url", name: qsTr("Link"), first: qsTr("Website URL") },
        { key: "text", name: qsTr("Text"), first: qsTr("Text") },
        { key: "wifi", name: qsTr("Wi-Fi"), first: qsTr("Network name (SSID)"),
          second: qsTr("Password (blank for an open network)") },
        { key: "email", name: qsTr("Email"), first: qsTr("Email address"),
          second: qsTr("Subject (optional)"), third: qsTr("Message (optional)") },
        { key: "phone", name: qsTr("Phone"), first: qsTr("Phone number") },
        { key: "sms", name: qsTr("SMS"), first: qsTr("Phone number"),
          second: qsTr("Message (optional)") },
        { key: "contact", name: qsTr("Contact"), first: qsTr("Full name"),
          second: qsTr("Phone (optional)"), third: qsTr("Email (optional)"),
          fourth: qsTr("Organization (optional)"), fifth: qsTr("Website (optional)") }
    ]
    readonly property var form: types[selectedType]

    function refreshHistory() {
        recentHistory = page === 2 ? [] : backend.history(page === 0)
    }

    function openRecent(value) {
        revealPassword = false
        backend.openHistory(page === 0, value)
    }

    Component.onCompleted: {
        refreshHistory()
        Qt.callLater(startFromLauncher)
    }

    function startFromLauncher() {
        switch (startupAction) {
        case "share-wifi":
            selectPage(2)
            backend.share()
            break
        case "saved-wifi":
            selectPage(2)
            backend.listSavedWifi()
            break
        case "scan-camera":
            startCamera()
            break
        case "scan-screen":
            startRegion()
            break
        case "create":
            selectPage(1)
            break
        }
    }
    onPageChanged: refreshHistory()
    onHasQrChanged: {
        if (!hasQr)
            revealPassword = false
        else
            revealResult()
    }
    onHasReadChanged: if (hasRead) revealResult()

    function revealResult() {
        if (narrow) {
            Qt.callLater(() => {
                if (narrow)
                    workspaceScroll.contentItem.contentY = Math.max(0, Math.min(
                        resultCard.y, workspaceGrid.height - workspaceScroll.availableHeight))
            })
        }
    }

    function blend(tint, amount) {
        const base = theme.background
        return Qt.rgba(base.r * (1 - amount) + tint.r * amount,
                       base.g * (1 - amount) + tint.g * amount,
                       base.b * (1 - amount) + tint.b * amount, 1)
    }

    function selectPage(index) {
        if (working || page === index)
            return
        backend.clear()
        revealPassword = false
        page = index
        workspaceScroll.contentItem.contentY = 0
        editor.contentItem.contentY = 0
        if (index === 1)
            selectType(selectedType)
    }

    function selectType(index) {
        if (working)
            return
        if (selectedType !== index) {
            editor.contentItem.contentY = 0
            selectedType = index
            first.clear()
            textBody.clear()
            second.clear()
            third.clear()
            fourth.clear()
            fifth.clear()
            hiddenNetwork.checked = false
            protectedSsid = ""
        }
        backend.clear()
        revealPassword = false
        if (form.key === "text")
            textBody.forceActiveFocus()
        else
            first.forceActiveFocus()
    }

    function startRegion() {
        if (working)
            return
        capturingScreen = true
        window.hide()
        captureDelay.start()
    }

    function startCamera() {
        if (!working && cameraReady)
            backend.scan(true, cameraPreferences.device === "custom"
                         ? cameraPreferences.customPath.trim() : cameraPreferences.device,
                         cameraPreferences.exposure, cameraPreferences.resolution)
    }

    function revealField(item) {
        const viewport = editor.contentItem
        const top = item.mapToItem(viewport.contentItem, 0, 0).y - 8
        const bottom = top + item.height + 16
        if (top < viewport.contentY || bottom - top > viewport.height)
            viewport.contentY = Math.max(0, top)
        else if (bottom > viewport.contentY + viewport.height)
            viewport.contentY = Math.max(0, Math.min(viewport.contentHeight - viewport.height,
                                                     bottom - viewport.height))
    }

    function invalidateCreatePreview() {
        if (page === 1 && hasQr)
            backend.clear()
    }

    function generate() {
        if (working || dialogOpen || (savedPasswordRequired && second.text.length === 0))
            return
        revealPassword = false
        backend.create(form.key, {
            first: form.key === "text" ? textBody.text : first.text,
            second: second.text, third: third.text, fourth: fourth.text,
            fifth: fifth.text, hidden: hiddenNetwork.checked
        })
    }

    function restoreWindow() {
        capturingScreen = false
        window.show()
        window.requestActivate()
    }

    Timer {
        id: captureDelay
        interval: 220
        onTriggered: {
            if (backend.busy)
                window.restoreWindow()
            else
                backend.scan(false, "")
        }
    }

    Connections {
        target: backend
        function onHistoryChanged() { window.refreshHistory() }
        function onSavedWifiListed(profiles) {
            savedWifiDialog.profiles = profiles
            savedWifiSearch.clear()
            savedWifiDialog.open()
        }
        function onCaptureFinished() {
            if (window.capturingScreen)
                window.restoreWindow()
        }
        function onManualRequested(ssid, hidden) {
            window.selectPage(1)
            window.selectType(2)
            window.protectedSsid = ssid
            first.text = ssid
            second.clear()
            hiddenNetwork.checked = hidden
            second.forceActiveFocus()
        }
    }

    Shortcut { sequence: "Alt+1"; enabled: !window.dialogOpen; onActivated: window.selectPage(0) }
    Shortcut { sequence: "Alt+2"; enabled: !window.dialogOpen; onActivated: window.selectPage(1) }
    Shortcut { sequence: "Alt+3"; enabled: !window.dialogOpen; onActivated: window.selectPage(2) }
    Shortcut {
        sequences: ["Ctrl+Return", "Ctrl+Enter"]
        enabled: !window.working && !window.dialogOpen
        onActivated: {
            if (window.page === 0)
                window.startRegion()
            else if (window.page === 1)
                window.generate()
            else
                backend.share()
        }
    }
    Shortcut {
        sequence: "Ctrl+Shift+C"
        enabled: !window.working && !window.dialogOpen && backend.payload.length > 0
        onActivated: backend.copy(false)
    }
    Shortcut { sequence: "Ctrl+Q"; onActivated: window.close() }
    Shortcut { sequence: "Escape"; enabled: backend.cameraRunning; onActivated: backend.cancelCamera() }
    Shortcut { sequence: "F1"; enabled: !window.dialogOpen; onActivated: help.open() }
    Shortcut {
        sequence: "?"
        enabled: !window.editing && !window.dialogOpen
        onActivated: help.open()
    }
    Shortcut {
        sequence: "Q"
        enabled: !window.editing && !window.dialogOpen
        onActivated: window.close()
    }

    component Caption: Label {
        color: window.muted
        font.pixelSize: 14
        wrapMode: Text.WordWrap
    }

    component Heading: Label {
        color: theme.foreground
        font.pixelSize: 27
        font.weight: Font.DemiBold
        wrapMode: Text.WordWrap
    }

    component Action: Button {
        id: control
        property bool primary: false
        implicitHeight: 42
        topInset: 0
        bottomInset: 0
        leftPadding: 16
        rightPadding: 16
        font.pixelSize: 14
        font.weight: Font.DemiBold
        contentItem: Text {
            text: control.text
            color: !control.enabled ? window.muted : control.primary ? theme.background : theme.foreground
            font: control.font
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: theme.radius
            color: !control.enabled ? window.panel :
                   control.primary ? (control.down ? Qt.darker(theme.accent, 1.15) : theme.accent) :
                   control.hovered || control.down ? window.accentWash : "transparent"
            border.color: control.activeFocus ? theme.accent : control.primary ? "transparent" : window.line
            border.width: control.activeFocus ? 2 : 1
        }
    }

    component Select: ComboBox {
        id: select
        implicitHeight: 46
        topInset: 0
        bottomInset: 0
        background: Rectangle {
            radius: theme.radius
            color: window.color
            border.color: select.activeFocus ? theme.accent : window.line
        }
    }

    component Field: Basic.TextField {
        id: field
        property bool scrollOnFocus: true
        Layout.fillWidth: true
        enabled: !window.working
        implicitHeight: 48
        font.pixelSize: 14
        selectByMouse: true
        color: theme.foreground
        placeholderTextColor: "transparent"
        leftPadding: 12
        rightPadding: 12
        topPadding: 20
        bottomPadding: 5
        background: Rectangle {
            color: window.color
            border.color: field.activeFocus ? theme.accent : window.line
            radius: theme.radius
        }
        Label {
            x: field.leftPadding
            y: 5
            width: field.availableWidth
            text: field.placeholderText
            color: field.activeFocus ? theme.accent : window.muted
            font.pixelSize: 11
            elide: Text.ElideRight
        }
        onActiveFocusChanged: if (activeFocus && scrollOnFocus) window.revealField(field)
        onAccepted: if (scrollOnFocus && window.page === 1) window.generate()
        onTextEdited: if (scrollOnFocus) window.invalidateCreatePreview()
    }

    component HistoryEntry: Action {
        id: entry
        required property string value
        text: value.replace(/\s+/g, " ").trim() || qsTr("Whitespace")
        enabled: !window.working
        font.pixelSize: 13
        font.weight: Font.Normal
        implicitHeight: 36
        leftPadding: 12
        rightPadding: 12
        topPadding: 0
        bottomPadding: 0
        background: Rectangle {
            color: entry.hovered || entry.activeFocus ? window.accentWash : window.color
            border.color: entry.activeFocus ? theme.accent : window.line
            border.width: entry.activeFocus || entry.hovered ? 1 : 0
            radius: theme.radius
        }
        contentItem: RowLayout {
            spacing: 8
            Text {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                text: entry.text
                textFormat: Text.PlainText
                color: entry.enabled ? theme.foreground : window.muted
                font: entry.font
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }
            Text {
                Layout.alignment: Qt.AlignVCenter
                text: Qt.application.layoutDirection === Qt.RightToLeft ? "‹" : "›"
                color: window.muted
                font.pixelSize: 18
                Accessible.ignored: true
            }
        }
    }

    component QrPreview: Image {
        property real availableSide
        readonly property int modules: sourceSize.width / 8
        readonly property real pixelRatio: Screen.devicePixelRatio
        readonly property int pixelsPerModule: modules > 0
            ? Math.floor(availableSide * pixelRatio / modules) : 0

        width: pixelsPerModule > 0 ? pixelsPerModule * modules / pixelRatio : availableSide
        height: width
        source: backend.qrImage
        smooth: false
        cache: false
        Accessible.name: qsTr("Generated QR code")
    }

    Dialog {
        id: cameraPreviewDialog
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(window.width - 36, 760)
        height: Math.min(window.height - 36, 560)
        padding: window.compact ? 14 : 18
        modal: true
        header: null
        closePolicy: Popup.NoAutoClose
        visible: backend.cameraRunning
        background: Rectangle {
            color: window.panel
            border.color: window.line
            radius: theme.radius
        }
        Overlay.modal: Rectangle { color: "#aa000000" }
        contentItem: ColumnLayout {
            spacing: 12
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Label {
                    Layout.fillWidth: true
                    text: qsTr("Camera scan")
                    color: theme.foreground
                    font.pixelSize: 19
                    font.weight: Font.DemiBold
                }
                Rectangle {
                    visible: backend.cameraStatus.length > 0
                    radius: theme.radius
                    color: window.accentWash
                    border.color: window.line
                    implicitHeight: 28
                    implicitWidth: cameraStatusLabel.implicitWidth + 18
                    Label {
                        id: cameraStatusLabel
                        anchors.centerIn: parent
                        text: backend.cameraStatus
                        color: theme.foreground
                        font.pixelSize: 12
                        font.weight: Font.Medium
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: "#000000"
                radius: theme.radius
                border.color: window.line
                clip: true

                CameraPreview {
                    id: liveCameraPreview
                    anchors.fill: parent
                    anchors.margins: 1
                    mirrored: mirrorPreviewToggle.checked
                    Component.onCompleted: backend.attachCameraPreview(liveCameraPreview)
                }

                // Subtle center viewfinder brackets to help frame QR codes.
                Canvas {
                    id: viewfinderGuide
                    anchors.fill: parent
                    visible: liveCameraPreview.hasFrame
                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.clearRect(0, 0, width, height)
                        const side = Math.min(width, height) * 0.62
                        const left = (width - side) / 2
                        const top = (height - side) / 2
                        const arm = Math.max(18, Math.min(34, side * 0.14))
                        ctx.strokeStyle = theme.accent
                        ctx.globalAlpha = 0.78
                        ctx.lineWidth = 3
                        ctx.lineCap = "round"
                        ctx.beginPath()
                        // Top-left
                        ctx.moveTo(left, top + arm); ctx.lineTo(left, top); ctx.lineTo(left + arm, top)
                        // Top-right
                        ctx.moveTo(left + side - arm, top); ctx.lineTo(left + side, top); ctx.lineTo(left + side, top + arm)
                        // Bottom-left
                        ctx.moveTo(left, top + side - arm); ctx.lineTo(left, top + side); ctx.lineTo(left + arm, top + side)
                        // Bottom-right
                        ctx.moveTo(left + side - arm, top + side); ctx.lineTo(left + side, top + side); ctx.lineTo(left + side, top + side - arm)
                        ctx.stroke()
                    }
                    onWidthChanged: requestPaint()
                    onHeightChanged: requestPaint()
                    Connections { target: theme; function onChanged() { viewfinderGuide.requestPaint() } }
                }

                ColumnLayout {
                    anchors.centerIn: parent
                    spacing: 10
                    visible: !liveCameraPreview.hasFrame
                    BusyIndicator {
                        Layout.alignment: Qt.AlignHCenter
                        running: visible
                    }
                    Label {
                        Layout.alignment: Qt.AlignHCenter
                        text: backend.cameraStatus || qsTr("Starting camera…")
                        color: "#ffffff"
                        font.pixelSize: 13
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                CheckBox {
                    id: mirrorPreviewToggle
                    checked: true
                    leftPadding: 0
                    text: qsTr("Mirror preview")
                }
                Item { Layout.fillWidth: true }
                Action {
                    text: qsTr("Cancel")
                    onClicked: backend.cancelCamera()
                }
            }
        }
    }

    Dialog {
        id: expandedQr
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(window.width - 48, 620)
        height: Math.min(window.height - 48, 620)
        padding: 22
        modal: true
        header: null
        background: Rectangle {
            color: window.panel
            border.color: window.line
            radius: theme.radius
        }
        Overlay.modal: Rectangle { color: "#99000000" }
        contentItem: ColumnLayout {
            spacing: 12
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                QrPreview {
                    anchors.centerIn: parent
                    availableSide: Math.min(parent.width, parent.height)
                }
            }
            Action {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Close")
                onClicked: expandedQr.close()
            }
        }
    }

    component InlineHistory: ColumnLayout {
        required property int limit
        Layout.fillWidth: true
        spacing: 6

        Rectangle {
            Layout.fillWidth: true
            Layout.topMargin: 3
            Layout.bottomMargin: 3
            implicitHeight: 1
            color: window.line
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.minimumHeight: 30
            Label {
                Layout.fillWidth: true
                text: window.page === 0 ? qsTr("Scan history") : qsTr("Create history")
                elide: Text.ElideRight
                color: theme.foreground
                font.pixelSize: 14
                font.weight: Font.DemiBold
            }
            Action {
                visible: window.earlierHistory.length > limit
                implicitHeight: 30
                leftPadding: 10
                rightPadding: 10
                font.pixelSize: 13
                font.weight: Font.Medium
                enabled: !window.working
                text: qsTr("View all")
                onClicked: historyDialog.open()
            }

        }
        Repeater {
            model: window.earlierHistory.slice(0, limit)
            delegate: HistoryEntry {
                required property string modelData
                Layout.fillWidth: true
                implicitHeight: 36
                value: modelData
                onClicked: window.openRecent(modelData)
            }
        }
        Caption {
            visible: window.recentHistory.length === 0
            text: qsTr("No history yet.")
        }
    }

    Dialog {
        id: historyDialog
        property bool scans: true
        property bool confirmClear: false
        property string clearStatus: ""
        property var entries: []
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(490, window.width - 32)
        padding: 20
        modal: true
        header: null
        onOpened: historyClose.forceActiveFocus()
        onAboutToShow: {
            confirmClear = false
            clearStatus = ""
            scans = window.page === 0
            entries = backend.history(scans)
        }
        background: Rectangle {
            color: window.panel
            border.color: window.line
            radius: theme.radius
        }
        Overlay.modal: Rectangle { color: "#99000000" }
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                text: historyDialog.scans ? qsTr("Scan history") : qsTr("Create history")
                color: theme.foreground
                font.pixelSize: 19
                font.weight: Font.DemiBold
            }
            ListView {
                id: historyList
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(contentHeight, Math.max(100, window.height - 225))
                visible: count > 0
                clip: true
                spacing: 6
                model: historyDialog.entries
                ScrollBar.vertical: ScrollBar {}
                delegate: HistoryEntry {
                    required property string modelData
                    width: historyList.width - (historyList.contentHeight > historyList.height ? 12 : 0)
                    value: modelData
                    onClicked: {
                        historyDialog.close()
                        window.openRecent(modelData)
                    }
                }
            }
            Caption {
                visible: historyList.count === 0
                text: qsTr("No history yet.")
            }
            Caption {
                visible: historyDialog.clearStatus.length > 0
                Layout.fillWidth: true
                text: historyDialog.clearStatus
            }
            RowLayout {
                Layout.fillWidth: true
                Action {
                    text: historyDialog.confirmClear ? qsTr("Confirm clear") : qsTr("Clear history")
                    enabled: historyList.count > 0
                    onClicked: {
                        if (!historyDialog.confirmClear) {
                            historyDialog.confirmClear = true
                            historyDialog.clearStatus = qsTr("Select Confirm clear to delete this history.")
                            return
                        }
                        historyDialog.confirmClear = false
                        historyDialog.clearStatus = backend.clearHistory(historyDialog.scans)
                            ? qsTr("History cleared.") : qsTr("Could not clear history.")
                        historyDialog.entries = backend.history(historyDialog.scans)
                        historyClose.forceActiveFocus()
                    }
                }
                Item { Layout.fillWidth: true }
                Action {
                    id: historyClose
                    text: qsTr("Close")
                    onClicked: historyDialog.close()
                }
            }
        }
    }

    Dialog {
        id: savedWifiDialog
        property var profiles: []
        readonly property var matches: {
            const terms = savedWifiSearch.text.toLocaleLowerCase().trim().split(/\s+/)
            return profiles.filter(profile => {
                const label = profile.label.toLocaleLowerCase()
                return terms.every(term => label.includes(term))
            })
        }
        onMatchesChanged: savedWifiPicker.currentIndex = matches.length > 0 ? 0 : -1
        onOpened: if (profiles.length > 0) savedWifiSearch.forceActiveFocus()
        function generateSelected() {
            const selected = matches[savedWifiPicker.currentIndex]
            if (selected) {
                close()
                backend.share(selected.uuid)
            }
        }
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(520, window.width - 48)
        padding: 20
        modal: true
        header: null
        background: Rectangle {
            color: window.panel
            border.color: window.line
            radius: theme.radius
        }
        Overlay.modal: Rectangle { color: "#99000000" }
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                text: qsTr("Saved Wi-Fi networks")
                color: theme.foreground
                font.pixelSize: 19
                font.weight: Font.DemiBold
            }
            Field {
                id: savedWifiSearch
                visible: savedWifiDialog.profiles.length > 0
                scrollOnFocus: false
                placeholderText: qsTr("Search saved networks")
                Accessible.name: placeholderText
                Keys.onDownPressed: savedWifiPicker.incrementCurrentIndex()
                Keys.onUpPressed: savedWifiPicker.decrementCurrentIndex()
                onAccepted: savedWifiDialog.generateSelected()
            }
            ListView {
                id: savedWifiPicker
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(contentHeight, Math.max(100, window.height - 230))
                Accessible.name: qsTr("Saved Wi-Fi networks")
                visible: count > 0
                clip: true
                spacing: 4
                model: savedWifiDialog.matches
                ScrollBar.vertical: ScrollBar {}
                delegate: Action {
                    id: networkRow
                    required property int index
                    required property var modelData
                    width: savedWifiPicker.width - (savedWifiPicker.contentHeight > savedWifiPicker.height ? 12 : 0)
                    implicitHeight: 38
                    text: modelData.label
                    primary: ListView.isCurrentItem
                    contentItem: Text {
                        text: networkRow.text
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: networkRow.primary ? theme.background : theme.foreground
                        font: networkRow.font
                        verticalAlignment: Text.AlignVCenter
                    }
                    onClicked: savedWifiPicker.currentIndex = index
                }
            }
            Caption {
                visible: savedWifiPicker.count === 0
                Layout.fillWidth: true
                text: savedWifiDialog.profiles.length === 0
                      ? qsTr("No other saved Wi-Fi networks.") : qsTr("No matching networks.")
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                Action {
                    text: qsTr("Close")
                    onClicked: savedWifiDialog.close()
                }
                Action {
                    visible: savedWifiPicker.count > 0
                    enabled: savedWifiPicker.currentIndex >= 0
                    primary: true
                    text: qsTr("Generate QR code")
                    onClicked: savedWifiDialog.generateSelected()
                }
            }
        }
    }

    Dialog {
        id: cameraSettings
        property bool fromScan: false
        property int scanCount: 0
        property int createCount: 0
        property string pendingClear: ""
        property string historyStatus: ""
        function refreshHistoryCounts() {
            scanCount = backend.history(true).length
            createCount = backend.history(false).length
        }
        function clearHistoryFor(scans) {
            const target = scans ? "scan" : "create"
            if (pendingClear !== target) {
                pendingClear = target
                historyStatus = qsTr("Select Confirm clear to delete this history.")
                return
            }
            pendingClear = ""
            historyStatus = backend.clearHistory(scans) ? qsTr("History cleared.") : qsTr("Could not clear history.")
            refreshHistoryCounts()
        }
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(680, window.width - 48)
        height: Math.min(implicitHeight, window.height - 32)
        padding: window.compact ? 16 : 20
        modal: true
        header: null
        function savePreferences() {
            const path = customCameraDevice.text.trim()
            const keepDevice = cameraDevice.currentValue === "custom" && !path
            const updated = {
                device: keepDevice ? window.cameraPreferences.device : (cameraDevice.currentValue || ""),
                customPath: keepDevice ? window.cameraPreferences.customPath : path,
                exposure: cameraExposure.currentValue || "adaptive",
                resolution: cameraResolution.currentValue || ""
            }
            if (Object.keys(updated).some(key => updated[key] !== window.cameraPreferences[key])) {
                window.cameraPreferences = updated
                backend.saveCameraPreferences(updated)
            }
        }
        onAboutToShow: {
            barIcon.checked = backend.barIconVisible()
            barIcon.failed = false
            refreshHistoryCounts()
            pendingClear = ""
            historyStatus = ""
            const prefs = window.cameraPreferences
            const detected = backend.cameraDevices()
            if (prefs.device && prefs.device !== "custom" && !detected.some(item => item.value === prefs.device)) {
                detected.push({ label: qsTr("Unavailable camera (%1)").arg(prefs.device), value: prefs.device })
            }
            cameraDevice.detected = detected
            cameraDevice.currentIndex = Math.max(0, cameraDevice.indexOfValue(prefs.device))
            customCameraDevice.text = prefs.customPath
            cameraExposure.currentIndex = Math.max(0, cameraExposure.indexOfValue(prefs.exposure))
            cameraResolution.currentIndex = Math.max(0, cameraResolution.indexOfValue(prefs.resolution))
        }
        onOpened: settingsClose.forceActiveFocus()
        onClosed: {
            savePreferences()
            fromScan = false
        }
        background: Rectangle {
            color: window.panel
            border.color: window.line
            radius: theme.radius
        }
        Overlay.modal: Rectangle { color: "#99000000" }
        contentItem: ColumnLayout {
            spacing: 14
            Label {
                text: qsTr("Settings")
                color: theme.foreground
                font.pixelSize: 21
                font.weight: Font.DemiBold
            }
            ScrollView {
                id: settingsScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredHeight: settingsBody.implicitHeight
                contentWidth: availableWidth
                contentHeight: settingsBody.implicitHeight
                clip: true
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                GridLayout {
                    id: settingsBody
                    width: settingsScroll.availableWidth
                    columns: window.narrow ? 1 : 2
                    columnSpacing: 20
                    rowSpacing: 16
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 350
                        Layout.alignment: Qt.AlignTop
                        spacing: 8
                        Label {
                            text: qsTr("Camera scanning")
                            color: theme.foreground
                            font.pixelSize: 16
                            font.weight: Font.DemiBold
                        }
                        Caption { text: qsTr("Camera") }
                        Select {
                            id: cameraDevice
                            property var detected: []
                            Layout.fillWidth: true
                            Accessible.name: qsTr("Camera")
                            textRole: "label"
                            valueRole: "value"
                            model: [{ label: qsTr("Automatic (first available)"), value: "" }]
                                .concat(detected, [{ label: qsTr("Custom device…"), value: "custom" }])
                        }
                        Caption {
                            Layout.fillWidth: true
                            visible: cameraDevice.detected.length === 0 && cameraDevice.currentValue !== "custom"
                            text: qsTr("No cameras detected.")
                        }
                        Field {
                            id: customCameraDevice
                            visible: cameraDevice.currentValue === "custom"
                            scrollOnFocus: false
                            placeholderText: qsTr("Device path (for example, /dev/video2)")
                            Accessible.name: qsTr("Camera device")
                        }
                        Caption {
                            Layout.fillWidth: true
                            visible: cameraDevice.currentValue === "custom" && !customCameraDevice.text.trim()
                            text: qsTr("Enter a path to use a custom camera.")
                        }
                        Caption { text: qsTr("Exposure") }
                        Select {
                            id: cameraExposure
                            Layout.fillWidth: true
                            Accessible.name: qsTr("Exposure")
                            textRole: "label"
                            valueRole: "value"
                            model: [
                                { label: qsTr("Adaptive"), value: "adaptive" },
                                { label: qsTr("Camera default"), value: "auto" },
                                { label: qsTr("Reduce glare"), value: "glare" },
                                { label: qsTr("Low light"), value: "low-light" }
                            ]
                        }
                        Caption { text: qsTr("Resolution") }
                        Select {
                            id: cameraResolution
                            Layout.fillWidth: true
                            Accessible.name: qsTr("Resolution")
                            textRole: "label"
                            valueRole: "value"
                            model: [
                                { label: qsTr("Camera default"), value: "" },
                                { label: "640 × 480", value: "640x480" },
                                { label: "1280 × 720", value: "1280x720" },
                                { label: "1920 × 1080", value: "1920x1080" }
                            ]
                        }
                        Caption {
                            Layout.fillWidth: true
                            text: qsTr("Adaptive tries different exposures automatically on supported cameras. Tilt a reflective code to move glare off it.")
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 220
                        Layout.alignment: Qt.AlignTop
                        spacing: 8
                        CheckBox {
                            id: barIcon
                            property bool failed: false
                            Layout.fillWidth: true
                            leftPadding: 0
                            text: qsTr("Show icon in Omarchy bar")
                            enabled: !window.working
                            onToggled: {
                                failed = false
                                backend.setBarIconVisible(checked)
                            }
                            Connections {
                                target: backend
                                function onBarIconSaved(success) {
                                    barIcon.failed = !success
                                    if (!success)
                                        barIcon.checked = backend.barIconVisible()
                                }
                            }
                        }
                        Caption {
                            Layout.fillWidth: true
                            visible: barIcon.failed
                            text: qsTr("Could not update the icon. Check that the QR Handler bar plugin is enabled.")
                        }
                        Label {
                            text: qsTr("History")
                            color: theme.foreground
                            font.pixelSize: 16
                            font.weight: Font.DemiBold
                        }
                        Caption {
                            Layout.fillWidth: true
                            text: qsTr("Scan and Create history are stored on this device. Wi-Fi and authenticator codes are excluded.")
                        }
                        Action {
                            Layout.fillWidth: true
                            text: cameraSettings.pendingClear === "scan" ? qsTr("Confirm clear") : qsTr("Clear scan history")
                            enabled: cameraSettings.scanCount > 0
                            onClicked: cameraSettings.clearHistoryFor(true)
                        }
                        Action {
                            Layout.fillWidth: true
                            text: cameraSettings.pendingClear === "create" ? qsTr("Confirm clear") : qsTr("Clear create history")
                            enabled: cameraSettings.createCount > 0
                            onClicked: cameraSettings.clearHistoryFor(false)
                        }
                        Caption {
                            visible: cameraSettings.historyStatus.length > 0
                            Layout.fillWidth: true
                            text: cameraSettings.historyStatus
                        }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                Action {
                    id: settingsClose
                    text: qsTr("Close")
                    onClicked: cameraSettings.close()
                }
                Action {
                    visible: cameraSettings.fromScan
                    text: qsTr("Scan with camera")
                    primary: true
                    enabled: cameraDevice.currentValue !== "custom" || customCameraDevice.text.trim().length > 0
                    onClicked: {
                        cameraSettings.savePreferences()
                        cameraSettings.close()
                        window.startCamera()
                    }
                }
            }
        }
    }

    Dialog {
        id: help
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(410, window.width - 32)
        title: qsTr("Keyboard shortcuts")
        header: null
        modal: true
        padding: 20
        background: Rectangle {
            color: window.panel
            border.color: window.line
            radius: theme.radius
        }
        Overlay.modal: Rectangle { color: "#99000000" }
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                text: help.title
                color: theme.foreground
                font.pixelSize: 19
                font.weight: Font.DemiBold
                Layout.bottomMargin: 4
            }
            Repeater {
                model: [
                    [qsTr("Scan"), "Alt+1"], [qsTr("Create"), "Alt+2"], [qsTr("Share Wi-Fi"), "Alt+3"],
                    [qsTr("Run the main action"), "Ctrl+Enter"],
                    [qsTr("Copy QR contents"), "Ctrl+Shift+C"],
                    [qsTr("Show shortcuts"), "F1 / ?"], [qsTr("Cancel or close dialog"), "Esc"],
                    [qsTr("Quit"), "Ctrl+Q / Q"]
                ]
                delegate: RowLayout {
                    required property var modelData
                    Caption { text: modelData[0]; Layout.fillWidth: true }
                    Label { text: modelData[1]; font.family: "monospace"; color: theme.accent }
                }
            }
            Action {
                text: qsTr("Close")
                Layout.alignment: Qt.AlignRight
                Layout.topMargin: 4
                onClicked: help.close()
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: window.narrow ? 14 : 30
        anchors.topMargin: window.narrow ? 12 : (window.compact ? 20 : 30)
        anchors.bottomMargin: window.narrow ? 12 : (window.compact ? 20 : 30)
        spacing: window.narrow ? 10 : (window.compact ? 15 : 20)
        LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        GridLayout {
            Layout.fillWidth: true
            columns: window.width < 490 ? 1 : 2
            columnSpacing: 13
            rowSpacing: 8
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Rectangle {
                    width: 35
                    height: 35
                    color: theme.accent
                    radius: theme.radius
                    Canvas {
                        id: mark
                        anchors.fill: parent
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.clearRect(0, 0, width, height)
                            ctx.fillStyle = theme.background
                            const squares = [[8, 8], [20, 8], [8, 20]]
                            for (const square of squares) {
                                ctx.fillRect(square[0], square[1], 7, 7)
                                ctx.clearRect(square[0] + 2, square[1] + 2, 3, 3)
                            }
                            ctx.fillRect(20, 20, 3, 3)
                            ctx.fillRect(24, 24, 3, 3)
                        }
                        Connections { target: theme; function onChanged() { mark.requestPaint() } }
                    }
                }
                Label {
                    Layout.fillWidth: true
                    text: qsTr("QR Handler")
                    font.pixelSize: 20
                    font.weight: Font.DemiBold
                    color: theme.foreground
                }
            }
            RowLayout {
                spacing: window.narrow ? 6 : 13
                Action {
                    text: qsTr("History")
                    visible: window.page !== 2
                    enabled: !window.working
                    onClicked: historyDialog.open()
                }
                Action {
                    text: qsTr("Settings")
                    enabled: !window.working
                    onClicked: cameraSettings.open()
                }
                Action { text: qsTr("Shortcuts"); onClicked: help.open() }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Repeater {
                model: window.tabs
                delegate: Action {
                    required property int index
                    required property string modelData
                    text: modelData
                    primary: window.page === index
                    enabled: !window.working
                    onClicked: window.selectPage(index)
                }
            }
            Item { Layout.fillWidth: true }
        }

        ScrollView {
            id: workspaceScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: 0
            clip: true
            contentWidth: availableWidth
            contentHeight: workspaceGrid.height
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

            Item {
                id: workspaceGrid
                width: workspaceScroll.availableWidth
                readonly property real wideHeight: Math.max(315, workspaceScroll.availableHeight)
                height: window.narrow ? formCard.height + 12 + resultCard.height : wideHeight
                readonly property bool rtl: Qt.application.layoutDirection === Qt.RightToLeft

            Rectangle {
                id: formCard
                width: window.narrow ? workspaceGrid.width :
                    Math.max(325, Math.min(workspaceGrid.width - 336, (workspaceGrid.width - 16) * 465 / 885))
                x: !window.narrow && workspaceGrid.rtl ? workspaceGrid.width - width : 0
                height: window.narrow
                    ? editorContents.implicitHeight + 2 * window.cardMargin +
                      (window.page === 1 ? createHeader.implicitHeight + generateButton.height + 20 : 0)
                    : workspaceGrid.wideHeight
                color: window.panel
                border.color: window.line
                radius: theme.radius

                ColumnLayout {
                    id: createHeader
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: window.cardMargin
                    spacing: window.compact ? 8 : 12
                    visible: window.page === 1

                    Heading {
                        Layout.fillWidth: true
                        text: qsTr("Create a QR code")
                    }
                Flow {
                    Layout.fillWidth: true
                    Layout.preferredHeight: implicitHeight
                    spacing: 6
                    Repeater {
                        model: window.types
                        delegate: Action {
                            required property int index
                            required property var modelData
                            text: modelData.name
                            primary: window.selectedType === index
                            enabled: !window.working
                            implicitHeight: 35
                            leftPadding: 9
                            rightPadding: 9
                            onClicked: window.selectType(index)
                        }
                    }
                }
                }

                ScrollView {
                    id: editor
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: createHeader.visible ? createHeader.bottom : parent.top
                    anchors.bottom: parent.bottom
                    anchors.margins: window.cardMargin
                    anchors.topMargin: createHeader.visible ? (window.compact ? 8 : 12) : window.cardMargin
                    anchors.bottomMargin: generateButton.visible ? window.cardMargin + generateButton.height + 12 : window.cardMargin
                    leftPadding: mirrored && needsScroll ? 10 : 0
                    rightPadding: !mirrored && needsScroll ? 10 : 0
                    readonly property bool needsScroll: !window.narrow && contentHeight > availableHeight + 1
                    contentWidth: availableWidth
                    contentHeight: editorContents.implicitHeight
                    clip: true
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ScrollBar.vertical: ScrollBar {
                        parent: editor
                        x: editor.mirrored ? 0 : editor.width - width
                        width: 7
                        height: editor.availableHeight
                        policy: editor.needsScroll
                                ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                    }

                    ColumnLayout {
                        id: editorContents
                        width: editor.availableWidth
                        spacing: 12

                        Heading {
                            Layout.fillWidth: true
                            visible: window.page !== 1
                            text: window.page === 0 ? qsTr("Scan a QR code") : qsTr("Share your Wi-Fi")
                        }
                        Caption {
                            Layout.fillWidth: true
                            Layout.bottomMargin: 8
                            visible: window.page !== 1
                            text: window.page === 0 ? qsTr("Read a code on your screen or use your camera.") :
                                  qsTr("Create a code guests can scan to join a Wi-Fi network.")
                        }

                        ColumnLayout {
                            visible: window.page === 0
                            Layout.fillWidth: true
                            spacing: 12
                            Action {
                                Layout.fillWidth: true
                                text: qsTr("Select screen area")
                                primary: true
                                enabled: !window.working
                                onClicked: window.startRegion()
                            }
                            Action {
                                Layout.fillWidth: true
                                text: backend.cameraRunning ? qsTr("Cancel camera scan") : qsTr("Scan with camera")
                                enabled: (!window.working && window.cameraReady) || backend.cameraRunning
                                onClicked: {
                                    if (backend.cameraRunning)
                                        backend.cancelCamera()
                                    else
                                        window.startCamera()
                                }
                            }
                            Action {
                                Layout.fillWidth: true
                                text: qsTr("Camera settings")
                                enabled: !window.working
                                onClicked: {
                                    cameraSettings.fromScan = true
                                    cameraSettings.open()
                                }
                            }
                            Caption {
                                visible: window.cameraPreferences.exposure === "adaptive"
                                Layout.fillWidth: true
                                text: qsTr("On supported cameras, exposure changes about every half second. Hold the code steady for a second or two.")
                            }
                        }

                        ColumnLayout {
                            id: createFields
                            visible: window.page === 1
                            Layout.fillWidth: true
                            spacing: 8

                            Field {
                                id: first
                                visible: window.form.key !== "text"
                                placeholderText: window.form.first
                                Accessible.name: placeholderText
                            }
                            Caption {
                                visible: window.form.key === "text"
                                text: qsTr("Text")
                            }
                            ScrollView {
                                id: textEditor
                                visible: window.form.key === "text"
                                Layout.fillWidth: true
                                Layout.preferredHeight: window.narrow ? 110 : Math.min(110, Math.max(58, editor.availableHeight - 32))
                                contentWidth: availableWidth
                                clip: true
                                background: Rectangle {
                                    color: window.color
                                    border.color: textBody.activeFocus ? theme.accent : window.line
                                    radius: theme.radius
                                }
                                TextArea {
                                    id: textBody
                                    onTextChanged: window.invalidateCreatePreview()
                                    onActiveFocusChanged: if (activeFocus) window.revealField(textEditor)
                                    enabled: !window.working
                                    color: theme.foreground
                                    font.pixelSize: 14
                                    selectByMouse: true
                                    padding: 12
                                    wrapMode: TextEdit.Wrap
                                    Accessible.name: qsTr("Text")
                                    background: null
                                }
                            }
                            Field {
                                id: second
                                visible: !!window.form.second
                                placeholderText: window.savedPasswordRequired ? qsTr("Password") : window.form.second || ""
                                Accessible.name: placeholderText
                                echoMode: window.form.key === "wifi" ? TextInput.Password : TextInput.Normal
                                inputMethodHints: window.form.key === "wifi" ? Qt.ImhSensitiveData : Qt.ImhNone
                            }
                            Caption {
                                visible: window.savedPasswordRequired
                                Layout.fillWidth: true
                                text: qsTr("The saved password is unavailable. Enter it to share this network.")
                            }
                            Field { id: third; visible: !!window.form.third; placeholderText: window.form.third || ""; Accessible.name: placeholderText }
                            Field { id: fourth; visible: !!window.form.fourth; placeholderText: window.form.fourth || ""; Accessible.name: placeholderText }
                            Field { id: fifth; visible: !!window.form.fifth; placeholderText: window.form.fifth || ""; Accessible.name: placeholderText }
                            CheckBox {
                                id: hiddenNetwork
                                leftPadding: 0
                                onToggled: window.invalidateCreatePreview()
                                onActiveFocusChanged: if (activeFocus) window.revealField(hiddenNetwork)
                                visible: window.form.key === "wifi"
                                enabled: !window.working
                                text: qsTr("Hidden network")
                            }
                        }

                        InlineHistory {
                            visible: window.page === 1 && window.hasQr && !window.inlineHistory &&
                                     window.earlierHistory.length > 0 && limit > 0
                            limit: window.formHistoryLimit
                        }

                        ColumnLayout {
                            visible: window.page === 2
                            Layout.fillWidth: true
                            spacing: 12

                            Action {
                                Layout.fillWidth: true
                                primary: true
                                text: qsTr("Show current network")
                                enabled: !window.working
                                onClicked: backend.share()
                            }
                            Action {
                                Layout.fillWidth: true
                                text: qsTr("Show other network")
                                enabled: !window.working
                                onClicked: backend.listSavedWifi()
                            }
                            Action {
                                Layout.fillWidth: true
                                text: qsTr("Enter network details")
                                enabled: !window.working
                                onClicked: {
                                    window.selectPage(1)
                                    window.selectType(2)
                                }
                            }
                        }
                    }
                }
                Action {
                    id: generateButton
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: window.cardMargin
                    anchors.leftMargin: window.cardMargin + editor.leftPadding
                    anchors.rightMargin: window.cardMargin + editor.rightPadding
                    visible: window.page === 1
                    primary: true
                    text: qsTr("Generate QR code")
                    enabled: !window.working && (!window.savedPasswordRequired || second.text.length > 0)
                    onClicked: window.generate()
                }
            }

            Rectangle {
                id: resultCard
                x: window.narrow || workspaceGrid.rtl ? 0 : formCard.width + 16
                y: window.narrow ? formCard.height + 12 : 0
                width: window.narrow ? workspaceGrid.width : workspaceGrid.width - formCard.width - 16
                height: !window.narrow ? workspaceGrid.wideHeight : (window.hasQr
                    ? Math.max(315, Math.min(420, workspaceScroll.availableHeight))
                    : window.hasRead ? 300 : 160 + Math.min(4, window.earlierHistory.length) * 42)
                color: window.panel
                border.color: window.line
                radius: theme.radius

                ColumnLayout {
                    id: resultColumn
                    anchors.fill: parent
                    anchors.margins: window.cardMargin
                    spacing: 12
                    // Reserve space for the preview and its controls before showing history.
                    readonly property real historyRoom: height - resultHeading.implicitHeight
                        - (emptyResultBox.visible ? emptyResult.implicitHeight + spacing : 0)
                        - (window.hasQr ? 220 + spacing : 0)
                        - (resultKind.visible ? resultKind.implicitHeight + spacing : 0)
                        - (resultScroll.visible ? (window.hasRead
                            ? Math.min(height, resultScroll.Layout.maximumHeight)
                            : resultScroll.Layout.preferredHeight) + spacing : 0)
                        - (passwordCaption.visible ? passwordCaption.implicitHeight + spacing : 0)
                        - (resultActions.visible ? resultActions.implicitHeight + spacing : 0) - spacing

                    Label {
                        id: resultHeading
                        Layout.fillWidth: true
                        text: window.page === 0 ? qsTr("Scan result") : qsTr("QR preview")
                        font.pixelSize: 17
                        font.weight: Font.DemiBold
                        color: theme.foreground
                    }

                    Item {
                        id: emptyResultBox
                        Layout.fillWidth: true
                        Layout.fillHeight: !window.inlineHistory
                        Layout.preferredHeight: emptyResult.implicitHeight
                        visible: !window.hasQr && !window.hasRead
                        Caption {
                            id: emptyResult
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width
                            horizontalAlignment: window.inlineHistory ? Text.AlignLeft : Text.AlignHCenter
                            text: window.page === 0 ? qsTr("Scanned contents will appear here.") :
                                  qsTr("Your QR code will appear here.")
                        }
                    }

                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        visible: window.hasQr
                        QrPreview {
                            anchors.centerIn: parent
                            availableSide: Math.min(parent.width, parent.height, 320)
                        }
                    }

                    Label {
                        id: resultKind
                        visible: window.hasRead || (window.hasQr && backend.network.length > 0)
                        Layout.fillWidth: true
                        text: window.hasRead ? backend.kind : backend.network
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        font.pixelSize: 15
                        font.weight: Font.DemiBold
                        color: theme.accent
                    }

                    ScrollView {
                        id: resultScroll
                        visible: window.hasRead || (window.hasQr && backend.network.length === 0)
                        Layout.fillWidth: true
                        Layout.fillHeight: window.hasRead
                        Layout.minimumHeight: 46
                        Layout.maximumHeight: window.hasRead ? Math.max(46, resultText.contentHeight + 24)
                                                              : Layout.preferredHeight
                        Layout.preferredHeight: window.hasRead ? Layout.maximumHeight
                            : Math.max(46, Math.min(56, resultText.contentHeight + 24))
                        contentWidth: availableWidth
                        clip: true
                        background: Rectangle {
                            radius: theme.radius
                            color: window.color
                            border.color: window.line
                        }
                        TextArea {
                            id: resultText
                            readOnly: true
                            text: visible ? backend.payload : ""
                            textFormat: TextEdit.PlainText
                            color: theme.foreground
                            font.pixelSize: 14
                            wrapMode: TextEdit.Wrap
                            selectByMouse: true
                            leftPadding: 12
                            rightPadding: 12
                            topPadding: 13
                            bottomPadding: 13
                            background: null
                        }
                    }

                    Caption {
                        id: passwordCaption
                        Layout.fillWidth: true
                        visible: window.hasQr && backend.network.length > 0
                        text: backend.password.length === 0 ? qsTr("Open network") :
                              window.revealPassword ? backend.password : qsTr("Password hidden")
                        textFormat: Text.PlainText
                        wrapMode: Text.WrapAnywhere
                        font.family: window.revealPassword ? "monospace" : Qt.application.font.family
                    }

                    Flow {
                        id: resultActions
                        visible: window.hasQr || window.hasRead
                        Layout.fillWidth: true
                        Layout.preferredHeight: implicitHeight
                        spacing: 7

                        Action {
                            leftPadding: 12
                            rightPadding: 12
                            visible: window.hasQr
                            text: qsTr("Enlarge QR code")
                            onClicked: expandedQr.open()
                        }
                        Action {
                            leftPadding: 12
                            rightPadding: 12
                            visible: window.hasRead || backend.network.length === 0
                            text: qsTr("Copy contents")
                            enabled: !window.working
                            onClicked: backend.copy(false)
                        }
                        Action {
                            leftPadding: 12
                            rightPadding: 12
                            visible: window.hasRead && backend.payload.toUpperCase().startsWith("WIFI:")
                            primary: true
                            enabled: !window.working
                            text: qsTr("Join Wi-Fi")
                            onClicked: backend.join()
                        }
                        Action {
                            leftPadding: 12
                            rightPadding: 12
                            visible: window.hasQr && backend.password.length > 0
                            text: window.revealPassword ? qsTr("Hide password") : qsTr("Show password")
                            onClicked: window.revealPassword = !window.revealPassword
                        }
                        Action {
                            leftPadding: 12
                            rightPadding: 12
                            visible: window.hasQr && backend.password.length > 0
                            text: qsTr("Copy password")
                            onClicked: backend.copy(true)
                        }
                    }

                    InlineHistory {
                        visible: window.inlineHistory
                        limit: window.historyLimit
                    }
                    Item {
                        visible: window.inlineHistory && !window.hasQr
                        Layout.preferredHeight: 0
                        Layout.fillHeight: true
                    }
                }
            }
        }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.minimumHeight: 22
            spacing: 9

            BusyIndicator {
                visible: backend.busy
                running: visible
                Layout.preferredWidth: 22
                Layout.preferredHeight: 22
            }
            Caption {
                Layout.fillWidth: true
                text: backend.message
                textFormat: Text.PlainText
                Accessible.name: text
            }
        }
    }
}
