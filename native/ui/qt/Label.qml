import QtQuick

Text {
    color: (typeof rootController !== "undefined" && rootController) ? rootController.ink : "#EDF1F2"
    font.pixelSize: 13
    textFormat: Text.PlainText
    elide: Text.ElideRight
    verticalAlignment: Text.AlignVCenter
}
