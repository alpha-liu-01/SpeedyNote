import QtQuick
import SpeedyNote 1.0

// What can be done with a notebook, with a folder, and what is new: the entries of the menus and sheets, and what they do
QtObject {
    /// book: path, name, left (days, -1 if it isn't deleted)
    function ofBook(book) {
        if (!book) return []
        if (book.left >= 0) return [ { icon: "undo", text: qsTr("Put back"), key: "back" }, { icon: "select", text: qsTr("Choose several"), key: "pick" }, { icon: "delete", text: qsTr("Delete for good"), key: "gone", danger: true } ]
        const all = App.tabs.length > 0 && App.canSplit ? [ { icon: "beside", text: qsTr("Open beside"), key: "beside" } ] : []
        all.push({ icon: "rename", text: qsTr("Rename"), key: "rename" }, { icon: "move", text: qsTr("Move to folder"), key: "move" }, { icon: "copy", text: qsTr("Duplicate"), key: "copy" })
        all.push({ icon: "star", text: qsTr("Category and rating"), key: "marks" })
        if (Shelf.hasFiles) all.push({ icon: "copy", text: qsTr("Save a copy"), key: "saveCopy" })
        const give = { icon: "share", text: Shelf.hasFiles ? qsTr("Export") : qsTr("Share or export"), key: "give" }
        if (Shelf.canSaveExports) all.unshift(give) // in reach on a phone held sideways
        else all.push(give)
        if (Shelf.oldCopyOf(book.path) !== "") all.push({ icon: "share", text: qsTr("Share the copy for 1.x"), key: "old" })
        if (Shelf.hasFiles) all.push({ icon: "open", text: qsTr("Show in the file manager"), key: "show" })
        return all.concat([ { icon: "select", text: qsTr("Choose several"), key: "pick" }, { icon: "delete", text: qsTr("Delete"), key: "delete", danger: true } ])
    }
    function doBook(key, book) {
        const one = [book.path]
        if (key === "beside") App.openNotebookBeside(book.path)
        else if (key === "rename") Shelf.rename(book.path)
        else if (key === "marks") Talk.open("marks", { paths: one })
        else if (key === "move") Talk.open("moveTo", { paths: one })
        else if (key === "copy") Shelf.duplicate(one)
        else if (key === "saveCopy") Shelf.saveCopy(book.path)
        else if (key === "give") Talk.open("give", { paths: one, title: book.name })
        else if (key === "old") Shelf.give([Shelf.oldCopyOf(book.path)], { kind: "snbx", withPdf: true })
        else if (key === "show") Shelf.showFile(book.path)
        else if (key === "pick") Library.pick(book.path)
        else if (key === "delete") Shelf.remove(one)
        else if (key === "back") Shelf.putBack(one)
        else if (key === "gone") Shelf.removeForGood(one)
    }
    /// folder: as in Library.tree
    function ofFolder(folder) {
        if (!folder) return []
        const all = [ { icon: "folder-add", text: qsTr("New folder in it"), key: "new" } ]
        if (!folder.root) all.push({ icon: "rename", text: qsTr("Rename"), key: "rename" })
        if (Shelf.hasFiles) all.push({ icon: "open", text: qsTr("Show in the file manager"), key: "show" })
        if (!folder.root) all.push({ icon: "delete", text: qsTr("Delete"), key: "delete", danger: true })
        else if (Shelf.roots.length > 1) all.push({ icon: "close", text: qsTr("Don't show it here any more"), key: "drop" })
        return all
    }
    function doFolder(key, folder) {
        if (key === "new") Shelf.newFolder(folder.id)
        else if (key === "rename") Shelf.renameFolder(folder.id)
        else if (key === "show") Shelf.showFile(folder.id.slice(7))
        else if (key === "delete") Shelf.removeFolder(folder.id)
        else if (key === "drop") Shelf.dropRoot(folder.id.slice(7))
    }
    readonly property var ofNew: [ { icon: "notebook", text: qsTr("Notebook with pages"), key: "pages" }, { icon: "canvas", text: qsTr("Endless canvas"), key: "canvas" }, { icon: "pdf", text: qsTr("Write on a PDF"), key: "pdf" },
        { icon: "open", text: Shelf.hasFiles ? qsTr("Open or import") : qsTr("Import notebooks"), key: "open" }, { icon: "folder-add", text: qsTr("Folder"), key: "folder" } ]
    function doNew(key) {
        if (key === "pdf") App.openPdf()
        else if (key === "open") Shelf.openFiles()
        else if (key === "folder") Shelf.newFolder(Library.place)
        else App.newNotebook(key === "canvas")
    }
}
