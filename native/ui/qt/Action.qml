import QtQuick

Rectangle {
    id: action
    required property string label
    property bool filled: false
    property bool danger: false
    signal clicked()
    width: 92; height: 38; radius: 10; activeFocusOnTab: true
    color: danger ? (filled ? (pointer.containsMouse ? "#962E22" : "#B44030") : (pointer.containsMouse ? "#FBEAE8" : "#DAFFFFFF"))
         : filled ? (pointer.containsMouse ? "#00565B" : "#006E70")
                  : (pointer.containsMouse ? "#DBF2F3" : "#DAFFFFFF")
    border.width: activeFocus ? 2 : 1
    border.color: activeFocus ? "#3978C9" : danger ? "#B44030" : filled ? "#006E70" : "#D0DFE7"
    Label {
        anchors.centerIn: parent
        color: action.filled ? "white" : (action.danger ? "#B44030" : "#006E70")
        text: action.label
        font.weight: Font.DemiBold
    }
    Accessible.role: Accessible.Button; Accessible.name: label
    Accessible.onPressAction: clicked()
    Keys.onReturnPressed: clicked(); Keys.onSpacePressed: clicked()
    MouseArea { id: pointer; anchors.fill: parent; cursorShape: Qt.PointingHandCursor; hoverEnabled: true; onClicked: action.clicked() }
}
