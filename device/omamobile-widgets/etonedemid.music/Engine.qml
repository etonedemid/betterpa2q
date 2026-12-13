import QtQuick
import Quickshell
import Quickshell.Io
import "Model.js" as Model

// The player behind the etonedemid.music home widget, ported from the
// etonedemid.music Omarchy bar plugin (its Service.qml) on the laptop. Each placed
// widget has one; they all drive the same mpv through its socket.
//
// mpv runs detached, outside the shell, and is driven over its JSON IPC
// socket. A plugin reload or shell restart therefore never cuts the music:
// the new instance reconnects to the same socket and picks the state back
// up from mpv's property events. mpv-mpris (if installed) exposes it to
// media keys and the Omarchy media widget as well.
Item {
  id: root

  // The widget's folder (host.dir): cava.conf and exclude.json live there.
  property string dir: ""
  // cava runs only while this is true (the widget is on screen) and music plays.
  property bool visualize: true

  readonly property string runtimeDir: Quickshell.env("XDG_RUNTIME_DIR") || "/tmp"
  readonly property string socketPath: runtimeDir + "/etonedemid-music.sock"
  readonly property string musicDir: Quickshell.env("HOME") + "/Music"
  readonly property string cavaConfig: dir + "/cava.conf"
  readonly property int barCount: 48

  // ---- Library
  // Every file found, and what's left after exclude.json.
  property var allTracks: []
  property var excludes: []
  readonly property var tracks: Model.applyExcludes(allTracks, excludes)
  // Cover image per folder, and the folders as albums.
  property var covers: ({})
  readonly property var albums: Model.buildAlbums(tracks, covers, musicDir)
  property bool scanned: false
  readonly property bool scanning: scanProc.running

  // ---- mpv state, mirrored from property-change events
  readonly property bool connected: mpv.connected
  property bool idle: true
  property bool paused: false
  property string path: ""
  property var metadata: ({})
  property string mediaTitle: ""
  property real position: 0
  property real duration: 0
  property real volume: 100
  property var playlist: []
  property int playlistPos: -1
  property bool loopFile: false
  property bool loopPlaylist: false
  property bool shuffled: false

  readonly property bool playing: connected && !idle && path !== ""
  readonly property bool audible: playing && !paused
  readonly property string repeatMode: loopFile ? "one" : loopPlaylist ? "all" : "off"
  readonly property string title: playing ? Model.trackTitle(metadata, mediaTitle, path) : ""
  readonly property string subtitle: {
    if (!playing) return ""
    var sub = Model.trackSubtitle(metadata)
    if (sub) return sub
    var rel = path.indexOf(musicDir + "/") === 0 ? path.slice(musicDir.length + 1) : path
    var slash = rel.lastIndexOf("/")
    return slash > 0 ? Model.oneLine(rel.slice(0, slash)) : ""
  }
  readonly property real progress: duration > 0 ? Math.max(0, Math.min(1, position / duration)) : 0

  // ---- Visualizer: 0..1 per bar, fed by cava only while something plays.
  property var levels: Model.zeros(barCount)

  // ---------------------------------------------------------------- library

  function rescan() {
    if (!scanProc.running) scanProc.running = true
    if (!coverProc.running) coverProc.running = true
  }

  Process {
    id: coverProc
    command: ["find", "-L", root.musicDir, "-type", "f",
              "-regextype", "posix-extended", "-iregex", Model.coverRegex(),
              "-printf", "%P\\n"]
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: root.covers = Model.parseCovers(text)
    }
  }

  Process {
    id: scanProc
    command: ["find", "-L", root.musicDir, "-type", "f",
              "-regextype", "posix-extended", "-iregex", Model.extensionRegex(),
              "-printf", "%P\\n"]
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: {
        root.allTracks = Model.parseLibrary(text, root.musicDir)
        root.scanned = true
      }
    }
  }

  FileView {
    path: root.dir !== "" ? root.dir + "/exclude.json" : ""
    watchChanges: true
    printErrors: false
    onFileChanged: reload()
    onLoaded: root.excludes = Model.parseExcludes(text())
    onLoadFailed: root.excludes = []
  }

  // -------------------------------------------------------------------- mpv

  property var pending: []
  property int connectTries: 0
  property bool launching: false

  Socket {
    id: mpv
    path: root.socketPath
    parser: SplitParser { onRead: function(line) { root.handleLine(line) } }
    onConnectionStateChanged: {
      if (connected) root.onMpvUp()
      else root.onMpvDown()
    }
  }

  Component.onCompleted: {
    rescan()
    // mpv may still be running from before a reload; pick it back up.
    mpv.connected = true
  }

  function writeLines(objects) {
    var out = ""
    for (var i = 0; i < objects.length; i++) out += JSON.stringify(objects[i]) + "\n"
    mpv.write(out)
    mpv.flush()
  }

  function send(command) {
    sendMany([command])
  }

  function sendMany(commands) {
    var objects = commands.map(function(c) { return { command: c } })
    if (mpv.connected) { writeLines(objects); return }
    root.pending = root.pending.concat(objects)
    ensureMpv()
  }

  function ensureMpv() {
    if (mpv.connected || root.launching) return
    root.launching = true
    Quickshell.execDetached([
      "mpv", "--idle=yes", "--no-video", "--no-terminal", "--force-window=no",
      "--audio-display=no", "--title=Music", "--volume-max=200", "--input-ipc-server=" + root.socketPath
    ])
    root.connectTries = 0
    retry.restart()
  }

  Timer {
    id: retry
    interval: 150
    repeat: true
    onTriggered: {
      if (mpv.connected || ++root.connectTries > 40) {
        stop()
        root.launching = false
        if (!mpv.connected) root.pending = []
        return
      }
      mpv.connected = true
    }
  }

  readonly property var observed: [
    "pause", "idle-active", "path", "metadata", "media-title", "duration",
    "time-pos", "volume", "playlist", "playlist-pos", "loop-file", "loop-playlist"
  ]

  function onMpvUp() {
    retry.stop()
    root.launching = false
    var objects = []
    for (var i = 0; i < observed.length; i++)
      objects.push({ command: ["observe_property", i + 1, observed[i]] })
    // Laptop speakers need headroom past 100%; also applies to an mpv that
    // was started before this setting existed.
    objects.push({ command: ["set_property", "volume-max", 200] })
    objects = objects.concat(root.pending)
    root.pending = []
    writeLines(objects)
  }

  function onMpvDown() {
    root.idle = true
    root.paused = false
    root.path = ""
    root.metadata = ({})
    root.mediaTitle = ""
    root.position = 0
    root.duration = 0
    root.playlist = []
    root.playlistPos = -1
  }

  function handleLine(line) {
    var msg
    try { msg = JSON.parse(line) } catch (e) { return }
    if (!msg || msg.event !== "property-change") return
    var d = msg.data
    switch (msg.name) {
    case "pause": root.paused = d === true; break
    case "idle-active": root.idle = d === true; break
    case "path": root.path = typeof d === "string" ? d : ""; break
    case "metadata": root.metadata = Model.normalizeMetadata(d); break
    case "media-title": root.mediaTitle = typeof d === "string" ? d : ""; break
    case "duration": root.duration = Number(d) || 0; break
    case "time-pos": root.position = Number(d) || 0; break
    case "volume": root.volume = Number(d) || 0; break
    case "playlist": root.playlist = Array.isArray(d) ? d : []; break
    case "playlist-pos": root.playlistPos = typeof d === "number" ? d : -1; break
    case "loop-file": root.loopFile = d !== false && d !== "no" && d !== undefined && d !== null; break
    case "loop-playlist": root.loopPlaylist = d !== false && d !== "no" && d !== undefined && d !== null; break
    }
  }

  // -------------------------------------------------------------- controls

  // The order last handed to mpv, so a second pick from the same list jumps
  // within the playlist instead of rebuilding it (and losing a shuffle).
  property var loadedPaths: []

  function shuffledFrom(first, rest) {
    var a = rest.slice()
    for (var i = a.length - 1; i > 0; i--) {
      var j = Math.floor(Math.random() * (i + 1))
      var t = a[i]; a[i] = a[j]; a[j] = t
    }
    return [first].concat(a)
  }

  // Play `track`, with `queue` (normally the list the user picked it from)
  // as what comes before and after it.
  function playTrack(track, queue) {
    if (!track) return
    queue = queue && queue.length ? queue : [track]
    var paths = queue.map(function(t) { return t.path })

    var sameAsLoaded = loadedPaths.length === paths.length
      && loadedPaths.slice().sort().join("\n") === paths.slice().sort().join("\n")
    if ((sameAsLoaded || Model.sameQueue(playlist, queue)) && mpv.connected) {
      for (var p = 0; p < playlist.length; p++) {
        if (playlist[p] && playlist[p].filename === track.path) {
          sendMany([["playlist-play-index", p], ["set_property", "pause", false]])
          return
        }
      }
    }

    var order
    if (shuffled) {
      order = shuffledFrom(track.path, paths.filter(function(x) { return x !== track.path }))
    } else {
      order = paths
    }
    var start = order.indexOf(track.path)
    var commands = [["stop"]]
    for (var i = 0; i < order.length; i++) commands.push(["loadfile", order[i], "append"])
    commands.push(["playlist-play-index", Math.max(0, start)])
    commands.push(["set_property", "pause", false])
    root.loadedPaths = order
    sendMany(commands)
  }

  function playPause() {
    if (playing) { send(["cycle", "pause"]); return }
    if (playlist.length > 0 && mpv.connected) {
      sendMany([["playlist-play-index", Math.max(0, playlistPos)], ["set_property", "pause", false]])
      return
    }
    if (tracks.length > 0) playTrack(shuffled ? tracks[Math.floor(Math.random() * tracks.length)] : tracks[0], tracks)
  }

  function next() { if (playing) send(["playlist-next"]) }

  function previous() {
    if (!playing) return
    if (position > 3 || playlistPos <= 0) send(["seek", 0, "absolute"])
    else send(["playlist-prev"])
  }

  function stop() { if (mpv.connected) send(["stop"]); root.loadedPaths = [] }

  function seekBy(seconds) { if (playing) send(["seek", seconds, "relative"]) }

  function seekTo(fraction) {
    if (playing) send(["seek", Math.max(0, Math.min(100, fraction * 100)), "absolute-percent"])
  }

  function changeVolume(delta) {
    var v = Math.max(0, Math.min(200, Math.round(volume + delta)))
    send(["set_property", "volume", v])
  }

  function toggleShuffle() {
    root.shuffled = !root.shuffled
    if (playing) send([root.shuffled ? "playlist-shuffle" : "playlist-unshuffle"])
  }

  function cycleRepeat() {
    var mode = Model.nextRepeat(repeatMode)
    sendMany([
      ["set_property", "loop-file", mode === "one" ? "inf" : "no"],
      ["set_property", "loop-playlist", mode === "all" ? "inf" : "no"]
    ])
  }

  // ------------------------------------------------------------- visualizer

  Process {
    id: cava
    running: root.audible && root.visualize && root.dir !== ""
    command: ["cava", "-p", root.cavaConfig]
    stdout: SplitParser {
      onRead: function(line) { root.levels = Model.parseFrame(line, root.barCount) }
    }
    onRunningChanged: if (!running) root.levels = Model.zeros(root.barCount)
  }
}
