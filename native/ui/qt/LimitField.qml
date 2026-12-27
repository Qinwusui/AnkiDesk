import QtQuick

Rectangle {
    id: field
    required property string title
    required property int minValue
    required property int maxValue
    property bool allowZero: false
    property alias input: editor
    readonly property bool valid: editor.acceptableInput && /^\d+$/.test(editor.text) && (Number(editor.text) >= minValue || (allowZero && Number(editor.text) === 0))
    width: 224; height: 38; radius: 8; color: "white"
    border.color: !valid ? "#B44030" : editor.activeFocus ? "#006E70" : "#D0DFE7"
    Label { x: 11; height: parent.height; text: field.title; color: "#516C81"; font.pixelSize: 13 }
    TextInput {
        id: editor; anchors.right: parent.right; anchors.rightMargin: 12; width: 70; height: parent.height
        activeFocusOnTab: true; selectByMouse: true; maximumLength: String(field.maxValue).length; color: "#142D42"; font.pixelSize: 15
        horizontalAlignment: TextInput.AlignRight; verticalAlignment: TextInput.AlignVCenter
        Accessible.name: field.title
        validator: IntValidator { bottom: field.allowZero ? 0 : field.minValue; top: field.maxValue; locale: "C" }
    }
}
