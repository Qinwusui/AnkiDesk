import QtQuick

Rectangle {
    id: field
    required property string title
    required property int minValue
    required property int maxValue
    property bool allowZero: false
    property alias input: editor
    readonly property var theme: (typeof rootController !== "undefined" && rootController) ? rootController : null
    readonly property bool valid: editor.acceptableInput && /^\d+$/.test(editor.text) && (Number(editor.text) >= minValue || (allowZero && Number(editor.text) === 0))
    width: 224
    height: 36
    radius: 8
    color: theme ? theme.cInput : "#101317"
    border.width: editor.activeFocus ? 2 : 1
    border.color: !valid ? (theme ? theme.danger : "#F87171") : editor.activeFocus ? (theme ? theme.teal : "#14B8A6") : (theme ? theme.cBorder : "#242931")
    Label {
        x: 11
        height: parent.height
        text: field.title
        color: field.theme ? field.theme.muted : "#939FA6"
        font.pixelSize: 12
    }
    TextInput {
        id: editor
        anchors.right: parent.right
        anchors.rightMargin: 12
        width: 72
        height: parent.height
        activeFocusOnTab: true
        selectByMouse: true
        maximumLength: String(field.maxValue).length
        color: field.theme ? field.theme.ink : "#EDF1F2"
        font.pixelSize: 14
        horizontalAlignment: TextInput.AlignRight
        verticalAlignment: TextInput.AlignVCenter
        Accessible.name: field.title
        validator: IntValidator { bottom: field.allowZero ? 0 : field.minValue; top: field.maxValue; locale: "C" }
    }
}
