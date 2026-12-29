import QtQuick

Image {
    anchors.fill: parent
    // Private pictures must not stay in Qt's cache.
    cache: String(source).includes("/art/")
    fillMode: Image.PreserveAspectCrop
    mipmap: true
}
