// The questions asked before the program quits (user-decided, 2026-12-15):
// the project's first, then the one closing each tool window asks (RAM
// Watch's list, the Lua Console's saved session, Macro Input's macros), each
// window shown for its question, and then the program quits with every
// window. Cancel at any question stops the quit, and nothing after it is
// asked. Customize's "When Chimera is closing, skip "unsaved changes" prompts
// and discard all" skips them all. A run nobody watches (--headless) ends at
// a question instead, as at any other. Main.qml makes one; the window test
// `quit questions` loads it with the tool windows and Qt's own quit.
import QtQuick

Item {
    id: quit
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
    // true only while the program quits: from the last answer through Qt's
    // round of closing every window, so that no window asks again as that
    // round closes it. A round some window refused leaves the program
    // running, and it is false again then, so every window asks again
    property bool leaving: false

    // every question, then `then` (the program quits, unless told otherwise)
    function ask(then) { quit.askProject(() => quit.askTools(then || (() => quit.now()))) }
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
    // the main window closed by the person: the questions first, then the
    // program quits with every window, a tool window floating on its own too
    // (Qt would keep the program running for it). Closed by the quit's own
    // round, it goes
    function mainClosing(close) {
        if (quit.leaving) return
        close.accepted = false
        quit.ask()
    }
    // nothing more to ask: the program quits. Qt's quit is queued: Qt then
    // closes every window in turn, and calls the quit off when one refuses.
    // Set back after that round, the program still running: a callback given
    // to Qt.callLater may join a batch queued before the quit and run before
    // it, but one it queues when it runs is queued after the quit
    function now() {
        quit.leaving = true
        Qt.quit()
        Qt.callLater(() => Qt.callLater(() => { quit.leaving = false }))
    }
}
