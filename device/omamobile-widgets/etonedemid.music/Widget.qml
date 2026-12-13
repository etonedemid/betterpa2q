// SPDX-License-Identifier: MIT
// Music on the home screen: the etonedemid.music bar plugin from the laptop, ported
// to an omamobile home widget (/usr/share/omamobile/shell/WIDGETS.md). The
// player is the plugin's own (Engine.qml, Model.js): mpv detached behind a
// socket, so the music keeps going when the home screen rebuilds this widget,
// and mpv-mpris puts it in the shade's media card and on the media keys.
// What it shows follows the card's height: one row is a strip (press the
// title for the album picker), two or three
// add the album picker (arrow buttons), the progress bar and all controls,
// four or more add the library.
import QtQuick
import QtQuick.Layouts
import Quickshell
import qs.Commons
import qs.Commons as Commons
import "Model.js" as Model

Item {
  id: widget

  property var host: null
  property var settings: ({})
  property bool editing: false
  property int cellsWide: 1
  property int cellsHigh: 1
  property bool shown: true

  readonly property color fg: host ? host.foreground : Commons.Color.menu.text
  readonly property color dim: host ? host.dimForeground : Commons.Color.muted
  readonly property color accent: Commons.Color.accent
  readonly property bool compact: cellsHigh < 2
  readonly property bool withLibrary: cellsHigh >= 4
  readonly property bool bars: settings.visualizer !== false
  // The album open in the library, or null for the list of albums.
  property var openAlbum: null
  // The picker's choice while nothing plays: the play button starts it.
  property var pickedEntry: null

  // Play a picker entry: an album from its first track (a random one with
  // shuffle on), or every song shuffled.
  function playEntry(entry) {
    if (!entry) return
    if (entry.all) { widget.shuffleAll(); return }
    var list = entry.tracks
    var first = engine.shuffled ? list[Math.floor(Math.random() * list.length)] : list[0]
    engine.playTrack(first, list)
  }
  // The strip's album picker: pressing the title opens it, and it closes
  // after a few seconds without a press.
  property bool stripPicking: false
  Timer { id: stripIdle; interval: 6000; onTriggered: widget.stripPicking = false }
  function toggleStripPicker() {
    if (widget.stripPicking) { widget.stripPicking = false; return }
    picker.follow()
    widget.stripPicking = true
    stripIdle.restart()
  }
  function stripStep(d) { picker.step(d); stripIdle.restart() }
  // ✓: play the album shown now, unless it is the one already playing.
  function pickStripEntry() {
    settleTimer.stop(); stripIdle.stop(); widget.stripPicking = false
    var i = albumList.currentIndex
    if (!engine.playing || i !== picker.playingIndex) { widget.pickedEntry = null; widget.playEntry(picker.entries[i]) }
  }

  function playOrPause() {
    if (!engine.playing && widget.pickedEntry) { widget.playEntry(widget.pickedEntry); widget.pickedEntry = null; return }
    engine.playPause()
  }

  Engine {
    id: engine
    dir: widget.host ? widget.host.dir : ""
    visualize: widget.shown && widget.bars
  }

  readonly property string titleText: engine.playing ? engine.title : "Music"
  readonly property string subtitleText: engine.playing ? engine.subtitle
    : !engine.scanned ? "Reading ~/Music…"
    : engine.tracks.length === 0 ? "~/Music has no songs yet"
    : engine.tracks.length + " songs · " + engine.albums.length + " albums"

  function shuffleAll() {
    if (engine.tracks.length === 0) return
    if (!engine.shuffled) engine.toggleShuffle()
    engine.playTrack(engine.tracks[Math.floor(Math.random() * engine.tracks.length)], engine.tracks)
  }

  // A tappable glyph, at least 44 px each way.
  component Glyph: Text {
    id: glyph
    property bool lit: true
    property int size: Style.font.displayLarge
    signal tapped()
    textFormat: Text.PlainText
    font.family: Style.font.family
    font.pixelSize: size
    color: lit ? widget.fg : widget.dim
    horizontalAlignment: Text.AlignHCenter
    verticalAlignment: Text.AlignVCenter
    Layout.preferredWidth: Math.max(44, implicitWidth + 12)
    Layout.preferredHeight: Math.max(44, implicitHeight)
    MouseArea { anchors.fill: parent; enabled: !widget.editing; onClicked: glyph.tapped() }
  }

  // ------------------------------------------------------------------ player
  Item {
    id: player
    anchors.left: parent.left
    anchors.right: parent.right
    anchors.top: parent.top
    height: widget.withLibrary ? Math.min(parent.height * 0.42, controls.implicitHeight + 2 * Style.spacing.xl) : parent.height

    // The visualizer, behind the controls: cava's bars, squeezed to fit.
    Item {
      id: viz
      visible: widget.bars && engine.audible
      anchors.fill: parent
      opacity: 0.22
      readonly property int count: Math.max(8, Math.min(48, Math.floor(width / 9)))
      readonly property var levels: Model.downsample(engine.levels, count)
      readonly property real barWidth: (width - (count - 1) * 2) / count
      Repeater {
        model: viz.visible ? viz.count : 0
        Rectangle {
          required property int index
          x: index * (viz.barWidth + 2)
          width: viz.barWidth
          height: Math.max(2, viz.height * 0.8 * (viz.levels[index] || 0))
          y: viz.height - height
          radius: Math.min(width / 2, 2)
          color: widget.accent
        }
      }
    }

    // One row: a strip.
    RowLayout {
      visible: widget.compact
      anchors.fill: parent
      anchors.leftMargin: Style.spacing.xl
      anchors.rightMargin: Style.spacing.md
      spacing: Style.spacing.md
      // the title; pressing it opens the album picker
      Item {
        Layout.fillWidth: true
        Layout.fillHeight: true
        readonly property var entry: widget.stripPicking ? picker.entries[albumList.currentIndex] : null
        ColumnLayout {
          anchors.left: parent.left
          anchors.right: parent.right
          anchors.verticalCenter: parent.verticalCenter
          spacing: 0
          Text { Layout.fillWidth: true; textFormat: Text.PlainText; elide: Text.ElideRight
                 text: parent.parent.entry ? (parent.parent.entry.name || "Loose songs") : widget.titleText
                 color: parent.parent.entry ? widget.accent : widget.fg
                 font.family: Style.font.family; font.pixelSize: Style.font.title; font.bold: true }
          Text { Layout.fillWidth: true; textFormat: Text.PlainText; elide: Text.ElideRight
                 text: parent.parent.entry
                       ? (albumList.currentIndex + 1) + " of " + picker.entries.length + " · " + parent.parent.entry.count
                         + (parent.parent.entry.count === 1 ? " song" : " songs")
                       : widget.subtitleText
                 color: widget.dim; font.family: Style.font.family; font.pixelSize: Style.font.bodySmall; visible: text !== "" }
        }
        MouseArea {
          anchors.fill: parent
          enabled: !widget.editing && engine.albums.length > 0
          onClicked: widget.toggleStripPicker()
        }
      }
      Glyph { visible: !widget.stripPicking && widget.cellsWide >= 3; text: "󰒮"; lit: engine.playing; size: Style.font.display; onTapped: engine.previous() }
      Glyph { visible: !widget.stripPicking; text: engine.audible ? "󰏤" : "󰐊"; size: Style.font.display; onTapped: widget.playOrPause() }
      Glyph { visible: !widget.stripPicking; text: "󰒭"; lit: engine.playing; size: Style.font.display; onTapped: engine.next() }
      Glyph { visible: widget.stripPicking; text: "󰅃"; size: Style.font.display
              lit: albumList.currentIndex > 0; opacity: lit ? 1 : 0.35; onTapped: widget.stripStep(-1) }
      Glyph { visible: widget.stripPicking; text: "󰅀"; size: Style.font.display
              lit: albumList.currentIndex < picker.entries.length - 1; opacity: lit ? 1 : 0.35; onTapped: widget.stripStep(1) }
      Glyph { visible: widget.stripPicking; text: "󰄬"; size: Style.font.display; color: widget.accent; onTapped: widget.pickStripEntry() }
    }

    // Two rows or more: title, progress and every control.
    ColumnLayout {
      id: controls
      visible: !widget.compact
      anchors.left: parent.left
      anchors.right: parent.right
      anchors.verticalCenter: parent.verticalCenter
      anchors.margins: Style.spacing.xl
      spacing: Style.spacing.md

      // Album picker: the arrows step one album at a time (the home screen
      // takes swipes). Shortly after the last press it switches to the album
      // shown while music plays; otherwise play starts it.
      Item {
        id: picker
        Layout.fillWidth: true
        Layout.preferredHeight: 52
        visible: engine.albums.length > 0
        readonly property var entries: [{ all: true, key: "", name: "All songs", parent: "", count: engine.tracks.length, cover: "" }].concat(engine.albums)
        // The entry for what plays now: its album, or All songs.
        readonly property int playingIndex: {
          if (!engine.playing) return -1
          for (var i = 1; i < entries.length; i++)
            if (engine.path.indexOf(engine.musicDir + "/" + entries[i].key + "/") === 0) return i
          return 0
        }
        function settle() {
          var i = albumList.currentIndex
          var entry = entries[i]
          if (!entry) return
          if (engine.playing) { if (i !== playingIndex) widget.playEntry(entry); widget.pickedEntry = null }
          else widget.pickedEntry = entry
        }
        function step(d) {
          var i = Math.max(0, Math.min(entries.length - 1, albumList.currentIndex + d))
          if (i === albumList.currentIndex) return
          albumList.currentIndex = i
          settleTimer.restart()
        }
        // wait for the last press, so stepping past albums doesn't start each one
        Timer { id: settleTimer; interval: 900; onTriggered: picker.settle() }
        function follow() {
          if (settleTimer.running) return
          var i = playingIndex >= 0 ? playingIndex : (widget.pickedEntry ? entries.indexOf(widget.pickedEntry) : 0)
          albumList.positionViewAtIndex(Math.max(0, i), ListView.Beginning)
          albumList.currentIndex = Math.max(0, i)
        }
        onPlayingIndexChanged: follow()
        onEntriesChanged: Qt.callLater(follow)

        Rectangle {
          anchors.fill: parent
          radius: Math.min(8, height / 2)
          color: Qt.rgba(widget.fg.r, widget.fg.g, widget.fg.b, settleTimer.running ? 0.10 : 0.05)
        }
        ListView {
          id: albumList
          anchors.fill: parent
          anchors.rightMargin: arrows.width
          clip: true
          interactive: false
          snapMode: ListView.SnapOneItem
          highlightRangeMode: ListView.StrictlyEnforceRange
          preferredHighlightBegin: 0
          preferredHighlightEnd: height
          highlightMoveDuration: 150
          boundsBehavior: Flickable.StopAtBounds
          model: picker.entries
          delegate: Item {
            id: entryRow
            required property var modelData
            required property int index
            width: ListView.view.width
            height: picker.height
            RowLayout {
              anchors.fill: parent
              anchors.leftMargin: Style.spacing.md
              spacing: Style.spacing.lg
              Item {
                Layout.preferredWidth: 40; Layout.preferredHeight: 40
                Image {
                  id: cover
                  anchors.fill: parent
                  source: entryRow.modelData.cover ? Model.fileUrl(entryRow.modelData.cover) : ""
                  sourceSize: Qt.size(80, 80)
                  asynchronous: true
                  fillMode: Image.PreserveAspectCrop
                }
                Text {
                  anchors.centerIn: parent
                  visible: cover.status !== Image.Ready
                  textFormat: Text.PlainText
                  text: "󰝚"
                  color: widget.accent; font.family: Style.font.family; font.pixelSize: Style.font.display
                }
              }
              ColumnLayout {
                Layout.fillWidth: true
                spacing: 0
                Text { Layout.fillWidth: true; textFormat: Text.PlainText; elide: Text.ElideRight
                       text: entryRow.modelData.name || "Loose songs"
                       color: entryRow.index === picker.playingIndex || entryRow.modelData === widget.pickedEntry ? widget.accent : widget.fg
                       font.family: Style.font.family; font.pixelSize: Style.font.title; font.bold: true }
                Text { Layout.fillWidth: true; textFormat: Text.PlainText; elide: Text.ElideRight
                       text: entryRow.modelData.count + (entryRow.modelData.count === 1 ? " song" : " songs")
                             + (entryRow.modelData.all ? " · shuffled" : entryRow.modelData.parent ? " · " + entryRow.modelData.parent : "")
                       color: widget.dim; font.family: Style.font.family; font.pixelSize: Style.font.caption }
              }
            }
            MouseArea {
              anchors.fill: parent
              enabled: !widget.editing
              // a tap plays the album shown, even the one already playing (from its start)
              onClicked: { settleTimer.stop(); widget.pickedEntry = null; widget.playEntry(entryRow.modelData) }
            }
          }
        }
        RowLayout {
          id: arrows
          anchors.right: parent.right
          anchors.verticalCenter: parent.verticalCenter
          spacing: 0
          Glyph { text: "󰅃"; size: Style.font.display; lit: albumList.currentIndex > 0
                  opacity: lit ? 1 : 0.35; onTapped: picker.step(-1) }
          Glyph { text: "󰅀"; size: Style.font.display; lit: albumList.currentIndex < picker.entries.length - 1
                  opacity: lit ? 1 : 0.35; onTapped: picker.step(1) }
        }
      }

      RowLayout {
        Layout.fillWidth: true
        spacing: Style.spacing.lg
        Text { text: "󰝚"; textFormat: Text.PlainText; color: widget.accent; font.family: Style.font.family; font.pixelSize: Style.font.displayLarge }
        ColumnLayout {
          Layout.fillWidth: true
          spacing: 0
          Text { Layout.fillWidth: true; textFormat: Text.PlainText; text: widget.titleText; elide: Text.ElideRight
                 color: widget.fg; font.family: Style.font.family; font.pixelSize: Style.font.heading; font.bold: true }
          Text { Layout.fillWidth: true; textFormat: Text.PlainText; text: widget.subtitleText; elide: Text.ElideRight
                 color: widget.dim; font.family: Style.font.family; font.pixelSize: Style.font.body; visible: text !== "" }
        }
      }

      // Progress: tap or drag along it to seek.
      ColumnLayout {
        Layout.fillWidth: true
        spacing: Style.spacing.xs
        visible: engine.playing
        Item {
          Layout.fillWidth: true
          Layout.preferredHeight: 20
          Rectangle {
            id: track
            anchors.left: parent.left; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
            height: 4; radius: 2
            color: Qt.rgba(widget.fg.r, widget.fg.g, widget.fg.b, 0.18)
            Rectangle { width: parent.width * engine.progress; height: parent.height; radius: 2; color: widget.accent }
          }
          MouseArea {
            anchors.fill: parent
            enabled: !widget.editing && engine.duration > 0
            onReleased: (mouse) => engine.seekTo(Math.max(0, Math.min(1, mouse.x / width)))
          }
        }
        RowLayout {
          Layout.fillWidth: true
          Text { textFormat: Text.PlainText; text: Model.formatTime(engine.position); color: widget.dim; font.family: Style.font.family; font.pixelSize: Style.font.caption }
          Item { Layout.fillWidth: true }
          Text { textFormat: Text.PlainText; text: Model.formatTime(engine.duration); color: widget.dim; font.family: Style.font.family; font.pixelSize: Style.font.caption }
        }
      }

      RowLayout {
        Layout.alignment: Qt.AlignHCenter
        spacing: widget.cellsWide >= 3 ? Style.spacing.xl : 0
        Glyph { text: "󰒝"; lit: engine.shuffled; color: engine.shuffled ? widget.accent : widget.dim; size: Style.font.display; onTapped: engine.toggleShuffle() }
        Glyph { text: "󰒮"; lit: engine.playing; onTapped: engine.previous() }
        Glyph { text: engine.audible ? "󰏤" : "󰐊"; size: Style.font.displayLarge * 1.4; color: widget.accent; onTapped: widget.playOrPause() }
        Glyph { text: "󰒭"; lit: engine.playing; onTapped: engine.next() }
        Glyph {
          text: engine.repeatMode === "one" ? "󰑘" : engine.repeatMode === "all" ? "󰑖" : "󰑗"
          color: engine.repeatMode === "off" ? widget.dim : widget.accent
          size: Style.font.display
          onTapped: engine.cycleRepeat()
        }
      }
    }
  }

  // ----------------------------------------------------------------- library
  Item {
    id: library
    visible: widget.withLibrary
    anchors.left: parent.left
    anchors.right: parent.right
    anchors.top: player.bottom
    anchors.bottom: parent.bottom
    anchors.leftMargin: Style.spacing.xl
    anchors.rightMargin: Style.spacing.xl
    anchors.bottomMargin: Style.spacing.md

    Rectangle { anchors.left: parent.left; anchors.right: parent.right; height: 1; color: Qt.rgba(widget.fg.r, widget.fg.g, widget.fg.b, 0.12) }

    RowLayout {
      id: libraryHeader
      anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
      anchors.topMargin: Style.spacing.sm
      height: 44
      Text {
        Layout.fillWidth: true
        textFormat: Text.PlainText
        elide: Text.ElideRight
        text: widget.openAlbum ? "󰅁 " + widget.openAlbum.name : "Albums"
        color: widget.fg; font.family: Style.font.family; font.pixelSize: Style.font.title; font.bold: true
        MouseArea { anchors.fill: parent; enabled: !widget.editing && widget.openAlbum !== null; onClicked: widget.openAlbum = null }
      }
      Text {
        textFormat: Text.PlainText
        text: widget.openAlbum ? "Play all" : "Shuffle all"
        color: widget.accent; font.family: Style.font.family; font.pixelSize: Style.font.body
        Layout.preferredHeight: 44
        verticalAlignment: Text.AlignVCenter
        MouseArea {
          anchors.fill: parent
          enabled: !widget.editing
          onClicked: widget.openAlbum ? engine.playTrack(widget.openAlbum.tracks[0], widget.openAlbum.tracks) : widget.shuffleAll()
        }
      }
    }

    ListView {
      anchors.left: parent.left; anchors.right: parent.right
      anchors.top: libraryHeader.bottom; anchors.bottom: parent.bottom
      clip: true
      interactive: !widget.editing
      boundsBehavior: Flickable.StopAtBounds
      model: widget.openAlbum ? widget.openAlbum.tracks : engine.albums
      delegate: Item {
        id: row
        required property var modelData
        required property int index
        readonly property bool isAlbum: widget.openAlbum === null
        readonly property bool current: isAlbum ? engine.path.indexOf(engine.musicDir + "/" + modelData.key + "/") === 0
                                                : modelData.path === engine.path
        width: ListView.view.width
        height: 48
        RowLayout {
          anchors.fill: parent
          spacing: Style.spacing.lg
          Image {
            visible: row.isAlbum
            Layout.preferredWidth: 36; Layout.preferredHeight: 36
            source: row.isAlbum && row.modelData.cover ? Model.fileUrl(row.modelData.cover) : ""
            sourceSize: Qt.size(72, 72)
            asynchronous: true
            fillMode: Image.PreserveAspectCrop
            Rectangle { anchors.fill: parent; visible: parent.status !== Image.Ready; color: Qt.rgba(widget.fg.r, widget.fg.g, widget.fg.b, 0.08) }
          }
          ColumnLayout {
            Layout.fillWidth: true
            spacing: 0
            Text { Layout.fillWidth: true; textFormat: Text.PlainText; elide: Text.ElideRight
                   text: row.isAlbum ? (row.modelData.name || "Loose songs") : row.modelData.title
                   color: row.current ? widget.accent : widget.fg; font.family: Style.font.family; font.pixelSize: Style.font.subtitle }
            Text { Layout.fillWidth: true; textFormat: Text.PlainText; elide: Text.ElideRight; visible: row.isAlbum
                   text: row.isAlbum ? row.modelData.count + (row.modelData.count === 1 ? " song" : " songs") + (row.modelData.parent ? " · " + row.modelData.parent : "") : ""
                   color: widget.dim; font.family: Style.font.family; font.pixelSize: Style.font.caption }
          }
        }
        MouseArea {
          anchors.fill: parent
          enabled: !widget.editing
          onClicked: row.isAlbum ? widget.openAlbum = row.modelData : engine.playTrack(row.modelData, widget.openAlbum.tracks)
        }
      }
    }
  }
}
