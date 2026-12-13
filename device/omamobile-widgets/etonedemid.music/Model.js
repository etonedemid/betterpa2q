.pragma library

// Pure helpers for etonedemid.music. Nothing here touches QML objects, so it
// can be exercised with plain node (see test.js).

// Everything mpv/ffmpeg can decode that people keep music in. Video
// containers are included: mpv plays their audio track with --no-video.
var EXTENSIONS = [
  "mp3", "flac", "ogg", "oga", "opus", "m4a", "m4b", "aac", "alac", "wav",
  "wave", "aif", "aiff", "aifc", "wma", "ape", "wv", "mpc", "tta", "ac3",
  "dts", "mka", "spx", "caf", "amr", "au", "snd", "mid", "midi", "mod",
  "xm", "it", "s3m", "dsf", "dff", "webm", "mp4", "mkv", "3gp"
]

var MAX_TRACKS = 50000
var MAX_PATH = 4096

function extensionRegex() {
  return ".*\\.(" + EXTENSIONS.join("|") + ")$"
}

// find -printf '%P\n' output (paths relative to the music root) → tracks,
// sorted naturally by relative path so albums stay in track order.
function parseLibrary(text, rootDir) {
  var lines = String(text || "").split("\n")
  var out = []
  for (var i = 0; i < lines.length && out.length < MAX_TRACKS; i++) {
    var rel = lines[i]
    if (!rel || rel.length > MAX_PATH) continue
    // Control characters can't survive mpv's playlist or a single-line label.
    if (/[\u0000-\u001f\u007f]/.test(rel)) continue
    var slash = rel.lastIndexOf("/")
    var file = slash >= 0 ? rel.slice(slash + 1) : rel
    var dot = file.lastIndexOf(".")
    out.push({
      path: rootDir + "/" + rel,
      rel: rel,
      title: dot > 0 ? file.slice(0, dot) : file,
      folder: slash >= 0 ? rel.slice(0, slash) : "",
      ext: dot > 0 ? file.slice(dot + 1).toLowerCase() : "",
      key: rel.toLowerCase()
    })
  }
  out.sort(function(a, b) { return naturalCompare(a.key, b.key) })
  return out
}

// Glob patterns over paths relative to ~/Music: * stays within a folder,
// ** crosses folders, ? is one character. Matching is case-insensitive.
function globToRegex(pattern) {
  var p = String(pattern || "")
  var out = ""
  for (var i = 0; i < p.length; i++) {
    var c = p[i]
    if (c === "*" && p[i + 1] === "*") { out += ".*"; i++ }
    else if (c === "*") out += "[^/]*"
    else if (c === "?") out += "[^/]"
    else out += c.replace(/[.+^${}()|[\]\\]/g, "\\$&")
  }
  return new RegExp("^" + out + "$", "i")
}

function parseExcludes(text) {
  try {
    var data = JSON.parse(String(text || "{}"))
    var list = Array.isArray(data) ? data : (data && Array.isArray(data.exclude) ? data.exclude : [])
    return list.filter(function(x) { return typeof x === "string" && x !== "" && x.length < 1000 }).slice(0, 500)
  } catch (e) {
    return []
  }
}

function applyExcludes(tracks, patterns) {
  if (!patterns || patterns.length === 0) return tracks
  var res = patterns.map(globToRegex)
  return tracks.filter(function(t) {
    for (var i = 0; i < res.length; i++) if (res[i].test(t.rel)) return false
    return true
  })
}

// "Track 2" before "Track 10". QML's JS engine ignores localeCompare's
// options, so numbers are compared by hand.
function naturalCompare(a, b) {
  var ra = String(a).match(/\d+|\D+/g) || [], rb = String(b).match(/\d+|\D+/g) || []
  for (var i = 0; i < Math.min(ra.length, rb.length); i++) {
    var x = ra[i], y = rb[i]
    if (x === y) continue
    var nx = /^\d/.test(x), ny = /^\d/.test(y)
    if (nx && ny) { var d = Number(x) - Number(y); if (d !== 0) return d; continue }
    return x.localeCompare(y)
  }
  return ra.length - rb.length
}

// Every whitespace-separated word must appear somewhere in the relative path.
function filterTracks(tracks, query) {
  var words = String(query || "").toLowerCase().split(/\s+/).filter(function(w) { return w !== "" })
  if (words.length === 0) return tracks
  return tracks.filter(function(t) {
    for (var i = 0; i < words.length; i++) if (t.key.indexOf(words[i]) === -1) return false
    return true
  })
}

function sameQueue(playlist, tracks) {
  if (!Array.isArray(playlist) || playlist.length !== tracks.length) return false
  for (var i = 0; i < tracks.length; i++)
    if (!playlist[i] || playlist[i].filename !== tracks[i].path) return false
  return true
}

function indexOfPath(tracks, path) {
  for (var i = 0; i < tracks.length; i++) if (tracks[i].path === path) return i
  return -1
}

function formatTime(seconds) {
  var s = Math.max(0, Math.floor(Number(seconds) || 0))
  var h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), r = s % 60
  var pad = function(n) { return n < 10 ? "0" + n : String(n) }
  return h > 0 ? h + ":" + pad(m) + ":" + pad(r) : m + ":" + pad(r)
}

// One cava frame "12;40;0;...;" → array of 0..1.
function parseFrame(line, count) {
  var parts = String(line || "").split(";")
  var out = []
  for (var i = 0; i < count; i++) {
    var v = Number(parts[i])
    out.push(isFinite(v) ? Math.max(0, Math.min(1, v / 100)) : 0)
  }
  return out
}

// Squeeze a frame into n bars, taking the loudest of each group so a narrow
// bar view still jumps on the kick drum.
function downsample(levels, n) {
  var out = []
  if (!levels || levels.length === 0) {
    for (var z = 0; z < n; z++) out.push(0)
    return out
  }
  var step = levels.length / n
  for (var i = 0; i < n; i++) {
    var from = Math.floor(i * step), to = Math.max(from + 1, Math.floor((i + 1) * step))
    var peak = 0
    for (var j = from; j < to && j < levels.length; j++) peak = Math.max(peak, levels[j])
    out.push(peak)
  }
  return out
}

function zeros(n) {
  var out = []
  for (var i = 0; i < n; i++) out.push(0)
  return out
}

// mpv reports tag names in whatever case the file used.
function normalizeMetadata(meta) {
  var out = {}
  if (!meta || typeof meta !== "object") return out
  for (var k in meta) {
    var v = meta[k]
    if (typeof v !== "string" && typeof v !== "number") continue
    out[String(k).toLowerCase()] = String(v).slice(0, 300)
  }
  return out
}

function oneLine(value, max) {
  return String(value || "").replace(/[\u0000-\u001f\u007f]+/g, " ").trim().slice(0, max || 300)
}

// Tag title first; untagged files show their file name without the
// extension (mpv's media-title keeps it), and streams fall back to mpv.
function trackTitle(meta, mediaTitle, path) {
  if (meta.title) return oneLine(meta.title)
  var file = String(path || "")
  file = file.slice(file.lastIndexOf("/") + 1)
  var dot = file.lastIndexOf(".")
  if (file && file.indexOf("://") === -1) return oneLine(dot > 0 ? file.slice(0, dot) : file)
  return oneLine(mediaTitle)
}

function trackSubtitle(meta) {
  var artist = oneLine(meta.artist || meta.album_artist || meta.albumartist || "")
  var album = oneLine(meta.album || "")
  if (artist && album) return artist + " · " + album
  return artist || album
}

// Repeat modes cycle off → all → one.
function nextRepeat(mode) {
  return mode === "off" ? "all" : mode === "all" ? "one" : "off"
}

// ---- Albums: every folder that holds tracks is one album; files loose in
// ~/Music itself form an album with an empty key (shown as "Singles").

// find output of cover images → { folder: relative image path }, preferring
// cover > folder > front > albumart (AlbumArtSmall is usually tiny).
function coverRank(file) {
  var f = file.toLowerCase()
  if (/^cover\./.test(f)) return 0
  if (/^folder\./.test(f)) return 1
  if (/^front\./.test(f)) return 2
  if (/^albumartlarge/.test(f)) return 3
  return 4
}

function parseCovers(text) {
  var lines = String(text || "").split("\n")
  var best = {}
  for (var i = 0; i < lines.length && i < MAX_TRACKS; i++) {
    var rel = lines[i]
    if (!rel || rel.length > MAX_PATH || /[\u0000-\u001f\u007f]/.test(rel)) continue
    var slash = rel.lastIndexOf("/")
    var folder = slash >= 0 ? rel.slice(0, slash) : ""
    var rank = coverRank(rel.slice(slash + 1))
    if (!best[folder] || rank < best[folder].rank) best[folder] = { rel: rel, rank: rank }
  }
  var out = {}
  for (var k in best) out[k] = best[k].rel
  return out
}

function coverRegex() {
  return ".*/(cover|folder|front|albumart[^/]*)\\.(jpe?g|png|webp)$"
}

function buildAlbums(tracks, covers, rootDir) {
  var byKey = {}
  var keys = []
  for (var i = 0; i < tracks.length; i++) {
    var t = tracks[i]
    if (!byKey[t.folder]) { byKey[t.folder] = []; keys.push(t.folder) }
    byKey[t.folder].push(t)
  }
  keys.sort(function(a, b) {
    if (a === "") return 1
    if (b === "") return -1
    return naturalCompare(a.toLowerCase(), b.toLowerCase())
  })
  return keys.map(function(key) {
    var slash = key.lastIndexOf("/")
    var list = byKey[key]
    return {
      key: key,
      name: slash >= 0 ? key.slice(slash + 1) : key,
      parent: slash >= 0 ? key.slice(0, slash) : "",
      tracks: list,
      count: list.length,
      cover: covers && covers[key] ? rootDir + "/" + covers[key] : "",
      search: (key + "\n" + list.map(function(x) { return x.key }).join("\n")).toLowerCase()
    }
  })
}

// An album matches when every word appears in its path or in one of its
// tracks' names, so searching for a song finds the album it's on.
function filterAlbums(albums, query) {
  var words = String(query || "").toLowerCase().split(/\s+/).filter(function(w) { return w !== "" })
  if (words.length === 0) return albums
  return albums.filter(function(a) {
    for (var i = 0; i < words.length; i++) if (a.search.indexOf(words[i]) === -1) return false
    return true
  })
}

function indexOfAlbum(albums, key) {
  for (var i = 0; i < albums.length; i++) if (albums[i].key === key) return i
  return -1
}

function folderOfPath(path, rootDir) {
  var p = String(path || "")
  if (p.indexOf(rootDir + "/") !== 0) return null
  var rel = p.slice(rootDir.length + 1)
  var slash = rel.lastIndexOf("/")
  return slash >= 0 ? rel.slice(0, slash) : ""
}

// file:// URL for an absolute path, with each segment percent-encoded so
// '#', '?' and '%' in folder names survive.
function fileUrl(path) {
  if (!path) return ""
  return "file://" + String(path).split("/").map(encodeURIComponent).join("/")
}
