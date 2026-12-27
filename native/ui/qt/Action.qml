import QtQuick

Rectangle {
    id: action
    required property string label
    property bool filled: false
    property bool danger: false
    property bool iconOnly: false
    property bool activeTint: false
    property string iconName: ""
    property int iconSize: 16
    property string tipText: ""
    signal clicked()

    readonly property var theme: (typeof rootController !== "undefined" && rootController) ? rootController : null
    readonly property bool isDark: theme ? theme.darkTheme : true
    readonly property color cFill: {
        if (danger) {
            if (filled) return pointer.containsMouse ? (isDark ? "#EF4444" : "#B91C1C") : (theme ? theme.cDangerFill : "#DC2626")
            return pointer.containsMouse ? (theme ? theme.cDangerTint : "#2B1314") : (theme ? theme.cInput : "#101317")
        }
        if (filled) return pointer.containsMouse ? (theme ? theme.tealHover : "#2DD4BF") : (theme ? theme.teal : "#14B8A6")
        if (activeTint) return theme ? theme.cAccentTint : "#102827"
        return pointer.containsMouse ? (theme ? theme.cHover : "#1C2026") : (theme ? theme.cInput : "#101317")
    }
    readonly property color cEdge: {
        if (activeFocus) return theme ? theme.teal : "#14B8A6"
        if (danger) return filled ? (theme ? theme.cDangerFill : "#DC2626") : (theme ? theme.cDangerBorder : "#682527")
        if (filled) return theme ? theme.teal : "#14B8A6"
        if (activeTint) return theme ? theme.cAccentBorder : "#1D5A54"
        return pointer.containsMouse ? (theme ? theme.cBorderStrong : "#323944") : (theme ? theme.cBorder : "#242931")
    }
    readonly property color cInk: {
        if (danger) return filled ? "#FFFFFF" : (theme ? theme.danger : "#F87171")
        if (filled) return theme ? theme.cOnAccent : "#041A18"
        if (activeTint) return theme ? theme.teal : "#14B8A6"
        return theme ? (pointer.containsMouse ? theme.ink : theme.muted) : "#EDF1F2"
    }

    width: iconOnly ? 32 : 92
    height: 32
    radius: 8
    activeFocusOnTab: true
    color: cFill
    border.width: activeFocus ? 2 : 1
    border.color: cEdge

    Row {
        anchors.centerIn: parent
        spacing: action.iconName !== "" && !action.iconOnly ? 5 : 0
        IconGlyph {
            visible: action.iconName !== ""
            iconName: action.iconName
            glyphColor: action.cInk
            width: action.iconSize
            height: action.iconSize
            anchors.verticalCenter: parent.verticalCenter
        }
        Label {
            visible: !action.iconOnly
            color: action.cInk
            text: action.label
            font.pixelSize: 12
            font.weight: Font.DemiBold
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    Accessible.role: Accessible.Button
    Accessible.name: tipText !== "" ? tipText : label
    Accessible.onPressAction: clicked()
    Keys.onReturnPressed: clicked()
    Keys.onSpacePressed: clicked()

    MouseArea {
        id: pointer
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        hoverEnabled: true
        onEntered: {
            if (action.theme && (action.iconOnly || action.tipText !== ""))
                action.theme.hoverTip = action.tipText !== "" ? action.tipText : action.label
        }
        onExited: {
            if (action.theme && action.theme.hoverTip === (action.tipText !== "" ? action.tipText : action.label))
                action.theme.hoverTip = ""
        }
        onClicked: action.clicked()
    }
    onVisibleChanged: {
        if (!visible && theme && theme.hoverTip === (tipText !== "" ? tipText : label))
            theme.hoverTip = ""
    }
}
