// The questions asked before the program quits (user-decided, 2026-12-15):
// the project's first, then the one closing each tool window asks (RAM
// Watch's list, the Lua Console's saved session, Macro Input's macros), each
// window shown for its question, and then the program quits. Cancel at any
// question stops the quit, and nothing after it is asked. Customize's "When
// Chimera is closing, skip unsaved prompts" skips them all. A run nobody
// watches (--headless) ends at a question instead, as at any other. Main.qml
// makes one; the window test `quit questions` loads it with the tool windows.
import QtQuick

Item {
    id: quit
    // the main window, which the program's quit closes first
    required property Window window
    // the project's question (Main's leaveProject), given what to do after it
    property var askProject: (then) => then()
    // the tool windows, in the order they are asked; each says whether it
    // has something to ask (asksOnQuit), and asks it (askOnQuit(then))
    property var tools: []
    // Customize's box: the tool windows' changes are let go without asking
    property bool skip: false
    // a window shown and brought over the others, for its question
    property var bring: (w) => { w.show(); w.raise() }
    // a run nobody watches: what ends it, given the window and its question
    property var blocked: null
    // set from the last answer until the program has quit, so that no window
    // asks again as the quit closes it; a quit that some window refused sets
    // it back, so the next close asks again
    property bool leaving: false
    // whether the project's question would be asked (Main binds it)
    property bool projectAsks: false

    // whether quitting now would ask anything
    function anything() { return quit.projectAsks || (!quit.skip && quit.tools.some((w) => w.asksOnQuit)) }

    // every question, then the program quits
    function ask() { quit.askProject(() => quit.askTools(() => quit.now())) }
    // the tool windows' questions alone, then the program quits (the core
    // stopped, and the project's question was answered there)
    function askToolsThenQuit() { quit.askTools(() => quit.now()) }
    // the tool windows' questions, from the one at `from`, then `then`
    function askTools(then, from) {
        if (quit.skip) { then(); return }
        let i = from || 0
        while (i < quit.tools.length && !quit.tools[i].asksOnQuit) i++
        if (i === quit.tools.length) { then(); return }
        const w = quit.tools[i]
        if (quit.blocked) { quit.blocked(w, w.quitQuestion); return }
        quit.bring(w)
        w.askOnQuit(() => quit.askTools(then, i + 1))
    }
    // nothing more to ask: the program quits. Qt's quit closes every window
    // and is called off when one refuses; the main window still shown then
    // means the program goes on, and its next close asks again
    function now() {
        quit.leaving = true
        Qt.quit()
        Qt.callLater(() => { if (quit.window.visible) quit.leaving = false })
    }
}
