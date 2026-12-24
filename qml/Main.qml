// Logos Tower: the view. logos_tower_core (on gamekit) runs the climb; this draws and steers.
import QtQuick 2.15
import QtQuick.Window 2.15

Item {
    id: root
    anchors.fill: parent
    implicitWidth: 720
    implicitHeight: 900
    focus: true
    activeFocusOnTab: true

    readonly property int worldW: 720
    readonly property int worldH: 900
    readonly property int playerVisualSize: 62
    readonly property real playerSize: (fr && fr.state && fr.state.playerSize) ? fr.state.playerSize : 44

    property string screen: "start"     // start | starting | play | over
    property var info: null
    property var fr: null
    property var held: ({ left: false, right: false })
    property bool stopping: false
    property bool endless: true
    property int inFlight: 0
    property int seq: 0
    property int drawn: 0
    property var scores: null
    property string posted: ""
    property string message: ""
    property var claimSt: ({ state: "" })
    property bool nameLoaded: false
    property int localBest: 0
    property bool parked: false         // another Basecamp tab is in front, see onDesktop()
    readonly property bool activeNow: Qt.application.state === Qt.ApplicationActive && root.visible && !root.parked
    readonly property var check: fr && fr.check ? fr.check : ({})
    readonly property bool checked: screen === "over" && check.state === "done" && !!check.result && check.result.ok === true
    readonly property var summary: checked ? check.result.summary : null
    readonly property bool askName: checked && info && info.scored && info.claimable && summary && summary.score > 0 && (posted === "" || posted === "posting")
    readonly property bool checkedWin: checked && fr && fr.won === true
    // A membership won and not claimed yet: only a button may start another game, because a claim
    // is signed by the game it was won in.
    readonly property bool keepWin: checkedWin && !!info && info.claimable && !info.scored
        && ["", "asking", "failed"].indexOf(claimSt && claimSt.state ? claimSt.state : "") >= 0
    readonly property int reached: fr ? (fr.landings || 0) + (fr.pending || 0) : 0
    readonly property var st: fr && fr.state ? fr.state : null

    // Basecamp doesn't tell a view that another tab is in front: the view stays visible and active,
    // but is moved off the desktop. Without frames the core pauses the climb.
    function onDesktop() {
        var g = root.mapToGlobal(0, 0)
        return g.x + root.width > Screen.virtualX && g.y + root.height > Screen.virtualY
            && g.x < Screen.virtualX + Screen.desktopAvailableWidth && g.y < Screen.virtualY + Screen.desktopAvailableHeight
    }
    onActiveNowChanged: if (!activeNow) held = { left: false, right: false }   // a key let go elsewhere isn't seen
    Timer { interval: 250; repeat: true; running: root.visible; onTriggered: root.parked = !root.onDesktop() }

    function call(method, args, cb) {
        function deliver(raw) {
            var v = raw
            for (var i = 0; i < 3 && typeof v === "string"; i++) {
                try { v = JSON.parse(v) } catch (e) { v = null }
            }
            if (cb) cb(v && typeof v === "object" ? v : { ok: false, error: "logos_tower_core did not answer" })
        }
        if (typeof logos === "undefined" || !logos || typeof logos.callModuleAsync !== "function") { Qt.callLater(deliver, ""); return }
        logos.callModuleAsync("logos_tower_core", method, args, deliver, 30000)
    }

    function start(board) {
        if (screen === "starting" || (screen === "over" && check.state !== "done")) return
        var climb = board === undefined ? root.endless : !!board
        forceActiveFocus()
        held = { left: false, right: false }
        endless = climb
        screen = "starting"
        stopping = false; posted = ""; message = ""; claimSt = { state: "" }
        call("newGame", [climb ? "{\"scored\":true}" : "{}"], function (r) {
            if (!r.ok) { screen = "start"; message = r.error || "could not start"; return }
            info = r
            endless = !!r.scored
            fr = null
            screen = "play"
            forceActiveFocus()
        })
    }

    function tick() {
        if (!info || inFlight >= 3) return
        var n = ++seq
        var id = info.gameId
        var input = { left: held.left, right: held.right, stop: stopping }
        inFlight++
        call("frame", [id, JSON.stringify(input)], function (f) {
            inFlight--
            if (!f.ok || n < drawn || !info || info.gameId !== id) return
            drawn = n
            fr = f
            if (f.score > root.localBest) root.localBest = f.score
            canvas.requestPaint()
            if (f.over) screen = "over"
        })
    }

    function refreshBoard() {
        call("leaderboard", [], function (r) {
            if (!r.ok) return
            scores = r
            if (!nameLoaded) { nameLoaded = true; nameField.text = r.nickname || "" }
        })
    }

    function post() {
        if (!askName || posted === "posting") return
        posted = "posting"
        root.forceActiveFocus()
        call("setNickname", [nameField.text], function () {
            call("postScore", [info.gameId], function (r) {
                posted = r.ok ? "posted" : (r.error || "not posted")
                refreshBoard()
            })
        })
    }

    function claimMembership() {
        if (!info || !checkedWin) return
        claimSt = { state: "asking" }
        var id = info.gameId
        call("claim", [id], function (r) {
            if (!info || info.gameId !== id) return
            claimSt = r && r.ok ? r : { state: "failed", message: root.claimSentence(r && r.error) }
        })
    }

    // One sentence. A refused claim sometimes comes back as JSON; that stays off the card.
    function claimSentence(msg) {
        if (msg == null || typeof msg === "object") return "The claim didn't go through."
        var s = String(msg).replace(/^\s+|\s+$/g, "")
        if (!s || s.charAt(0) === "{" || s.charAt(0) === "[" || s.indexOf("{") >= 0) return "The claim didn't go through."
        var nl = s.indexOf("\n")
        if (nl >= 0) s = s.slice(0, nl).replace(/\s+$/g, "")
        var dot = s.indexOf(". ")
        if (dot >= 0) s = s.slice(0, dot + 1)
        if (s.charAt(s.length - 1) !== ".") s += "."
        return s
    }

    function claimLine() {
        if (!checked || !info || info.scored) return ""
        if (!info.claimable)
            return checkedWin ? "This was a practice game: it isn't seeded from a public beacon, so it can't be claimed or posted." : ""
        var s = claimSt && claimSt.state ? claimSt.state : ""
        if (s === "asking") return "Asking the gifter: it replays your game and checks its proofs, then registers a membership on the LEZ testnet. This takes a minute or two; a new game stops it."
        if (s === "pending") return "Requested: waiting for the chain to confirm it."
        if (s === "active") return "Your membership is active. Restart Basecamp to start using it: a running Logos Delivery node can't switch it on."
        if (s === "failed") return root.claimSentence(claimSt.message)
        return "A win can claim an RLN membership: the right to send on Logos Delivery, free, paid for by the game's gifter."
    }

    function claimButtonText() {
        var s = claimSt && claimSt.state ? claimSt.state : ""
        if (s === "active") return "Membership active"
        if (s === "asking" || s === "pending") return "Claiming…"
        return "Claim RLN membership"
    }

    function boardText() {
        if (!scores) return "LEADERBOARD\n—"
        var out = "LEADERBOARD"
        if (scores.status !== "online") out += "\n" + scores.status
        var e = scores.entries || []
        for (var i = 0; i < e.length; i++) out += "\n" + e[i].rank + "  " + (e[i].name || "anonymous") + "  " + e[i].score
        return e.length ? out : out + "\n—"
    }

    // How a membership climb that wasn't won ended.
    function lostText() {
        var how = fr.why === "fell" ? "Fell after " : fr.why === "stopped" ? "Gave up after " : "Time ran out after "
        return how + reached + " of " + (info ? info.goal : "?") + " landings"
    }

    // While the climb goes on: what is left of a membership game.
    function climbLine() {
        var goal = info ? info.goal : 0
        if (!fr || !goal || reached < goal) return "landings " + reached + " / " + goal
        if (fr.pending > 0) return "all " + goal + " landings made, the floor holds: proving " + fr.pending
        var left = Math.max(0, Math.ceil(((info.params ? info.params.minTicks : 0) - (fr.tick || 0)) / (info.tickHz || 60)))
        return "all " + goal + " landings proven, the floor holds: " + left + " s to go"
    }

    function overText() {
        if (check.state === "done" && check.result && check.result.reason === "not won") return lostText()
        if (!checked) return check.state === "done" ? "The climb doesn't check:\n" + (check.result ? check.result.reason : "?") : "checking the climb…"
        var how = fr && fr.why === "goal" ? "" : fr && fr.why === "stopped" ? "FINISHED" : fr && fr.why === "time" ? "TIME" : ""
        var height = summary.score
        if (typeof height !== "number" || height < 0) height = 0
        var out = (how ? how + "\n" : "") + "HEIGHT " + height
        if (info.scored && summary.height > height) out += "\nreached " + summary.height + ", the rest wasn't proven in time"
        if (summary.bestCombo > 0) out += "\nbest combo x" + summary.bestCombo
        if (summary.landings > 0) out += "\nλ landings proven " + summary.landings
        if (summary.pending > 0) out += "\n" + summary.pending + (summary.pending === 1 ? " landing" : " landings") + " not proven"
        if (posted === "posted") out += "\nposted"
        else if (posted !== "" && posted !== "posting" && posted !== "skipped") out += "\nnot posted: " + posted
        else if (!info.claimable) out += "\noffline run, not for the board"
        return out
    }

    function platformFill(kind) {
        if (kind === "ice") return "#b9d2dc"
        if (kind === "moving") return "#c8d8de"
        if (kind === "crumb") return "#d2c2a6"
        if (kind === "spring") return "#a7c4b4"
        if (kind === "narrow") return "#e7eef1"
        return "#f7fafb"
    }

    function handleKey(event, down) {
        event.accepted = true
        if (event.isAutoRepeat) return
        var k = event.key
        if (k === Qt.Key_Left || k === Qt.Key_A) held.left = down
        else if (k === Qt.Key_Right || k === Qt.Key_D) held.right = down
        else if (down && (k === Qt.Key_Space || k === Qt.Key_Up || k === Qt.Key_W)) {
            if (screen === "start") start(true)
            else if (screen === "over" && !askName && !keepWin) start()
        } else if (down && k === Qt.Key_R) {
            if (screen === "play") stopping = true
            else if (!askName && !keepWin) start()
        } else event.accepted = false
    }

    Keys.enabled: !nameField.activeFocus
    Keys.onPressed: function (event) { handleKey(event, true) }
    Keys.onReleased: function (event) { handleKey(event, false) }

    Timer {
        interval: 16; repeat: true
        running: root.activeNow && (root.screen === "play" || (root.screen === "over" && root.check.state !== "done"))
        onTriggered: root.tick()
    }
    Timer {
        interval: root.screen === "play" ? 15000 : 4000; repeat: true; triggeredOnStart: true
        running: root.activeNow
        onTriggered: root.refreshBoard()
    }
    onAskNameChanged: if (askName) Qt.callLater(function () { if (askName) { nameField.forceActiveFocus(); nameField.selectAll() } })
    Timer {
        interval: 3000; repeat: true
        running: root.activeNow && !!root.info && (root.claimSt.state === "asking" || root.claimSt.state === "pending")
        onTriggered: {
            var id = root.info.gameId
            root.call("claimStatus", [id], function (r) {
                if (!root.info || root.info.gameId !== id) return
                if (r && r.ok && r.state) root.claimSt = r
            })
        }
    }

    component CardButton: Rectangle {
        id: button
        property alias text: buttonLabel.text
        signal clicked()
        anchors.horizontalCenter: parent && !(parent instanceof Row) ? parent.horizontalCenter : undefined
        width: buttonLabel.implicitWidth + 28
        height: 36
        radius: 18
        color: "#f7fafb"
        Text {
            id: buttonLabel
            anchors.centerIn: parent
            color: "#1c2a2f"; font.bold: true; font.pixelSize: 14
        }
        MouseArea {
            anchors.fill: parent
            cursorShape: button.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: button.clicked()
        }
    }

    Rectangle { anchors.fill: parent; color: "#5f7881" }

    Canvas {
        id: canvas
        readonly property real k: Math.min(root.width / root.worldW, (root.height - 32) / root.worldH)
        width: root.worldW * k
        height: root.worldH * k
        x: (root.width - width) / 2
        y: (root.height - 32 - height) / 2
        antialiasing: true
        onKChanged: requestPaint()
        onPaint: {
            var ctx = getContext("2d")
            ctx.reset()
            ctx.scale(k, k)
            var g = ctx.createLinearGradient(0, 0, 0, root.worldH)
            g.addColorStop(0, "#5f7881")
            g.addColorStop(1, "#7a939b")
            ctx.fillStyle = g
            ctx.fillRect(0, 0, root.worldW, root.worldH)
            var L = root.worldW * 0.20, R = root.worldW * 0.80
            ctx.fillStyle = "rgba(0,0,0,0.16)"
            ctx.fillRect(0, 0, L, root.worldH)
            ctx.fillRect(R, 0, root.worldW - R, root.worldH)
            ctx.fillStyle = "rgba(255,255,255,0.10)"
            ctx.fillRect(L - 3, 0, 3, root.worldH)
            ctx.fillRect(R, 0, 3, root.worldH)
            if (!root.st) return
            var plats = root.st.platforms || []
            var ph = root.st.platformH || 14
            for (var i = 0; i < plats.length; i++) {
                var p = plats[i]
                ctx.fillStyle = root.platformFill(p.kind)
                ctx.fillRect(p.x, p.y, p.w, ph)
                if (p.kind === "spring") {
                    ctx.fillStyle = "#6a838b"
                    ctx.fillRect(p.x + p.w * 0.2, p.y - 3, p.w * 0.6, 3)
                } else if (p.kind === "ice") {
                    ctx.fillStyle = "rgba(255,255,255,0.35)"
                    ctx.fillRect(p.x + 2, p.y + 2, Math.max(4, p.w - 4), 3)
                } else if (p.kind === "moving") {
                    ctx.fillStyle = "#6a838b"
                    ctx.fillRect(p.x + 4, p.y + 5, Math.max(6, p.w - 8), 3)
                } else if (p.kind === "crumb") {
                    ctx.fillStyle = "rgba(90,70,40,0.35)"
                    ctx.fillRect(p.x + 3, p.y + 4, Math.max(4, p.w - 6), 2)
                }
                if (p.mark) {
                    ctx.fillStyle = "#6A838B"
                    ctx.fillRect(p.x, p.y + ph - 3, p.w, 3)
                    ctx.fillStyle = "#1c2a2f"
                    ctx.font = "bold 15px sans-serif"
                    ctx.textAlign = "center"
                    ctx.textBaseline = "middle"
                    ctx.fillText(String(p.floor), p.x + p.w / 2, p.y + ph / 2 - 1)
                }
            }
        }

        Image {
            id: lambda
            source: "player-lambda.png"
            visible: root.screen === "play" || root.screen === "start"
            width: root.playerVisualSize * parent.k
            height: root.playerVisualSize * parent.k
            property real ps: root.playerSize
            x: root.st ? (root.st.px + (ps - root.playerVisualSize) / 2) * parent.k : (root.worldW / 2 - root.playerVisualSize / 2) * parent.k
            y: root.st ? (root.st.py + (ps - root.playerVisualSize) / 2) * parent.k : (root.worldH - 200) * parent.k
            smooth: true
        }
    }

    MouseArea {
        anchors.fill: parent
        onPressed: {
            if (root.askName) { nameField.forceActiveFocus(); return }
            root.forceActiveFocus()
            if (root.screen === "start") root.start(true)
        }
    }

    Row {
        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
        anchors.topMargin: 12; anchors.leftMargin: 16; anchors.rightMargin: 16
        z: 1
        Text {
            text: "HEIGHT " + Math.max(0, root.fr && root.fr.score > 0 ? root.fr.score : 0)
            color: "white"; font.bold: true; font.pixelSize: 14
        }
        Item { width: 18; height: 1 }
        Text {
            text: root.st && root.st.combo > 0 ? ("COMBO x" + root.st.combo) : ""
            color: "#dfe8eb"; font.bold: true; font.pixelSize: 14
        }
        Item { width: 18; height: 1 }
        Text {
            visible: !!(root.fr && root.fr.pending > 0 && root.screen === "play")
            text: root.fr ? ("proving " + root.fr.pending + "…") : ""
            color: "#c5d4d9"; font.pixelSize: 13
        }
        Item { width: Math.max(12, parent.width - 340); height: 1 }
        Text {
            text: "BEST " + Math.max(root.localBest, root.fr ? root.fr.score : 0)
            color: "white"; font.bold: true; font.pixelSize: 14
        }
    }

    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top; anchors.topMargin: 48
        z: 2
        text: root.st ? (root.st.shout || "") : ""
        color: "white"; font.bold: true; font.pixelSize: 22
        opacity: root.st && root.st.shoutFrames > 0 ? Math.min(1, root.st.shoutFrames / 16) : 0
        visible: opacity > 0.05
    }

    Rectangle {
        anchors.top: parent.top; anchors.topMargin: 70
        anchors.right: parent.right; anchors.rightMargin: 12
        width: 200
        height: Math.min(boardLabel.implicitHeight + 16, root.height - 120)
        color: "#1c2a2fcc"
        z: 2
        Text {
            id: boardLabel
            anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 8
            text: root.boardText()
            textFormat: Text.PlainText   // names come from other players
            color: "#dfe8eb"
            font.pixelSize: 12; font.family: "monospace"
            wrapMode: Text.Wrap
        }
    }

    Rectangle {
        anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
        height: 32; color: "#1c2a2f"
        Text {
            anchors.centerIn: parent
            text: root.screen === "start" || root.screen === "starting" ? "Space or click to climb"
                : root.screen === "over" ? (root.askName || root.keepWin || root.check.state !== "done" ? "" : "Space / R again")
                : root.endless ? "← → / A D    " + (root.fr && root.fr.height > root.fr.score ? "at " + root.fr.height + ", counted once proven" : "best height scores") + "    R ends the climb"
                : "← → / A D    " + root.climbLine() + "    R gives up"
            color: "#dfe8eb"; font.pixelSize: 13
        }
    }

    Rectangle {
        id: card
        visible: root.screen !== "play" && !root.askName
        anchors.centerIn: parent
        width: Math.min(440, parent.width - 48)
        height: cardCol.implicitHeight + 40
        color: "#4a6169"
        radius: 8
        z: 3
        Column {
            id: cardCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 22
            spacing: 14
            Text {
                id: cardText
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                color: "#f7fafb"
                font.pixelSize: 18; font.bold: true
                text: root.screen === "over" ? root.overText()
                    : root.screen === "starting" ? "a new tower…"
                    : root.message !== "" ? root.message
                    : "Logos Tower\n\nJump Higher than anyone else and climb up the leaderboard.\nJumping from the edge launches you higher"
            }
            Text {
                visible: root.screen === "over" && root.claimLine() !== ""
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                color: "#f7fafb"
                font.pixelSize: 14
                text: root.claimLine()
            }
            CardButton {
                visible: root.screen === "over" && root.checkedWin && !!root.info && root.info.claimable
                text: root.claimButtonText()
                enabled: !root.claimSt.state || root.claimSt.state === "failed"
                onClicked: root.claimMembership()
            }
            Row {
                id: modes
                visible: root.screen === "start" || (root.screen === "over" && root.check.state === "done")
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 10
                CardButton { text: "Climb for the board"; onClicked: root.start(true) }
                CardButton { text: "Play for a membership"; onClicked: root.start(false) }
            }
        }
    }

    Rectangle {
        visible: root.askName
        anchors.centerIn: parent
        width: 360
        height: root.checkedWin ? 318 : 220
        color: "#f7fafb"
        border.color: "#1c2a2f"; border.width: 2
        z: 4
        Rectangle { anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom; width: 8; color: "#6A838B" }
        Text {
            id: nameTitle
            anchors.top: parent.top; anchors.topMargin: 18; anchors.horizontalCenter: parent.horizontalCenter
            horizontalAlignment: Text.AlignHCenter
            text: root.summary ? root.summary.score + " floors for the board" : ""
            color: "#1c2a2f"; font.pixelSize: 18; font.bold: true
        }
        Rectangle {
            anchors.top: nameTitle.bottom; anchors.topMargin: 16; anchors.horizontalCenter: parent.horizontalCenter
            width: 240; height: 36
            color: "#ffffff"; border.color: "#6A838B"
            TextInput {
                id: nameField
                anchors.fill: parent; anchors.margins: 6
                color: "#1c2a2f"; font.pixelSize: 16
                maximumLength: 24; selectByMouse: true; clip: true
                onAccepted: root.post()
            }
        }
        Text {
            visible: root.checkedWin
            anchors.top: nameTitle.bottom
            anchors.topMargin: 118
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: 24
            anchors.rightMargin: 24
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            color: "#1c2a2f"
            font.pixelSize: 13
            text: root.claimLine()
        }
        Rectangle {
            visible: root.checkedWin && root.info && root.info.claimable
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 52
            width: nameClaimLabel.implicitWidth + 28
            height: 32
            radius: 16
            color: "#6A838B"
            Text {
                id: nameClaimLabel
                anchors.centerIn: parent
                text: root.claimButtonText()
                color: "#f7fafb"
                font.bold: true
                font.pixelSize: 13
            }
            MouseArea {
                anchors.fill: parent
                enabled: !root.claimSt.state || root.claimSt.state === "" || root.claimSt.state === "failed"
                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                onClicked: root.claimMembership()
            }
        }
        Text {
            anchors.bottom: parent.bottom; anchors.bottomMargin: 18; anchors.left: parent.left; anchors.leftMargin: 28
            text: root.posted === "posting" ? "saving…" : "save"
            color: "#1c2a2f"; font.pixelSize: 16; font.bold: true
            MouseArea { anchors.fill: parent; anchors.margins: -8; onClicked: root.post() }
        }
        Text {
            anchors.bottom: parent.bottom; anchors.bottomMargin: 18; anchors.right: parent.right; anchors.rightMargin: 28
            text: "skip"; color: "#6A838B"; font.pixelSize: 16
            MouseArea { anchors.fill: parent; anchors.margins: -8; onClicked: { root.posted = "skipped"; root.forceActiveFocus() } }
        }
    }
}
