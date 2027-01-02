import QtQuick
import SpeedyNote 1.0

// What SpeedyNote is made of
Column {
    id: sheet
    property var values: ({})
    spacing: 12
    Label { width: parent.width; text: qsTr("Licences"); size: Theme.large; weight: Theme.strong }
    Repeater {
        model: [["SpeedyNote", "GPL 3"], ["Qt", "LGPL 3"], ["MuPDF", "AGPL 3"], ["MicroTeX", "MIT"], ["Computer Modern, AMS and doublestroke, fonts for formulas", "Knuth License, OFL 1.1, free"], ["Caveat, font for handwriting, The Caveat Project Authors", "OFL 1.1"], ["Yozai, font for handwriting, LXGW and Y.OzVox", "OFL 1.1"], ["Adwaita icons, GNOME", "LGPL 3, CC BY-SA 3.0, CC0"], ["Material Symbols, Google", "Apache 2.0"], ["Fluent UI System Icons, Microsoft", "MIT"], ["miniz", "MIT"], ["ncnn, Tencent", "BSD 3-Clause"], ["PP-OCRv6 and PP-OCRv5, PaddlePaddle: what reads the handwriting", "Apache 2.0"], ["Lists of words from FrequencyWords, OpenSubtitles and Wikipedia, for reading handwriting", "CC BY-SA 4.0"], ["llama.cpp, for reading thoroughly", "MIT"], ["PaddleOCR-VL, PaddlePaddle: what reads thoroughly", "Apache 2.0"], ["shaderc, glslang and SPIRV-Tools, for graphics chips", "Apache 2.0, BSD 3-Clause, MIT"]].concat(Qt.platform.os === "android" ? [["Turnip of Mesa, for graphics chips of phones", "MIT"]] : [])
        Column {
            required property var modelData
            width: sheet.width; spacing: 1
            Label { width: parent.width; wrapMode: Text.Wrap; text: parent.modelData[0] }
            Label { width: parent.width; wrapMode: Text.Wrap; text: parent.modelData[1]; color: Theme.dim; size: Theme.small }
        }
    }
    Button { anchors.right: parent.right; label: qsTr("Done"); onClicked: Talk.close() }
}
