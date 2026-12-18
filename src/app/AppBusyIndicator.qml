import QtQuick
import QtQuick.Controls

BusyIndicator {
    // Linux desktop themes can supply a light palette on our dark canvas.
    // Fusion draws with text; Basic draws with dark.
    Binding on palette.text {
        when: Qt.platform.os === "linux"
        value: "#f2f4f8"
    }
    Binding on palette.dark {
        when: Qt.platform.os === "linux"
        value: "#f2f4f8"
    }
}
