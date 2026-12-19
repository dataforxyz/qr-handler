import QtQuick
import qs.Commons
import qs.Ui

// A QR button for the bar. Left click opens QR Handler, or offers to install it
// when it isn't installed yet; right click installs or updates it from this
// plugin's checkout.
BarWidget {
  id: root
  moduleName: "dataforxyz.qr-handler"
  readonly property bool showBarIcon: setting("showBarIcon", false)
  visible: showBarIcon
  implicitWidth: showBarIcon ? button.implicitWidth : 0
  implicitHeight: showBarIcon ? button.implicitHeight : 0

  function shellQuote(value) {
    return "'" + String(value).replace(/'/g, "'\\''") + "'"
  }

  readonly property string setup: decodeURIComponent(String(Qt.resolvedUrl("../bin/plugin-setup")).replace(/^file:\/\//, ""))
  // root.bar.run invokes bash -lc, and omarchy-launch-floating-terminal-with-presentation
  // evaluates its arguments again inside bash -c, so quote for both shell layers.
  readonly property string setupCommand: "omarchy-launch-floating-terminal-with-presentation "
    + shellQuote(shellQuote(setup))

  BarIconButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    text: "󰐲"
    tooltipText: "QR Handler"
    onPressed: function(mouseButton) {
      if (!root.bar)
        return
      if (mouseButton === Qt.LeftButton)
        root.bar.run("if command -v qr-handler >/dev/null; then exec qr-handler open; else exec "
          + root.setupCommand + "; fi")
      else if (mouseButton === Qt.RightButton)
        root.bar.run("exec " + root.setupCommand)
    }
  }
}
