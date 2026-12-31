import QtQuick

// Some Android tablet drivers deliver a pen stream without a mouse/touch stream
// for Flickable. Only take the pen once it moves vertically, leaving taps alone.
DragHandler {
    required property Flickable scroller
    property bool blocked: false
    property real from
    signal started()
    target: null
    acceptedDevices: PointerDevice.Stylus
    xAxis.enabled: false
    enabled: !blocked && scroller.interactive && scroller.contentHeight > scroller.height
    onActiveChanged: {
        if (!active) return
        scroller.cancelFlick()
        from = scroller.contentY
        started()
    }
    onActiveTranslationChanged: {
        if (!active) return
        const top = scroller.originY, bottom = top + scroller.contentHeight - scroller.height
        scroller.contentY = Math.max(top, Math.min(bottom, from - activeTranslation.y))
    }
}
