// SPDX-License-Identifier: GPL-2.0-only
import CoreGraphics
import CoreText
import Foundation

// Compiled alongside SpektraLab’s FilmLayout to reuse its private factory imprints.
extension FilmLayout {
    /// A continuous factory strip in the same coordinates as the original gate.
    fileprivate static func factoryStrip(_ geometry: FilmGeometry, from lower: Double, to upper: Double) -> FilmGeometry {
        var film = geometry
        film.sLo = lower
        film.sHi = upper
        film.cs = (lower + upper) / 2
        film.canvas.width = Int(ceil((upper - lower) / (1.5 * film.px)))
        film.dxCodes.removeAll(keepingCapacity: true)
        imprints(&film)
        return film
    }
}

extension Data {
  fileprivate mutating func le<T: FixedWidthInteger>(_ value: T) {
    var little = value.littleEndian
    Swift.withUnsafeBytes(of: &little) { append(contentsOf: $0) }
  }
}

private func unit(_ mm: Double) -> Int32 { Int32((mm * 10_000).rounded()) }

/// Shape points are relative to their minimum control-point coordinates. The same
/// glyph can be placed at any position without repeating its contour in the ROM.
private struct Shape {
  let x: Double
  let y: Double
  let bytes: Data

  init?(_ path: CGPath) {
    let box = path.boundingBox
    guard !box.isNull && !box.isEmpty else { return nil }
    let ox = box.minX
    let oy = box.minY
    var ends: [UInt16] = []
    var points = Data()
    var count = 0
    var open = false
    func close() {
      if open {
        ends.append(UInt16(count - 1))
        open = false
      }
    }
    func point(_ p: CGPoint, _ tag: UInt8) {
      points.le(unit(p.x - ox))
      points.le(unit(p.y - oy))
      points.le(tag)
      count += 1
    }
    path.applyWithBlock { item in
      let e = item.pointee
      switch e.type {
      case .moveToPoint:
        close()
        point(e.points[0], 1)
        open = true
      case .addLineToPoint: point(e.points[0], 1)
      case .addQuadCurveToPoint:
        point(e.points[0], 0)
        point(e.points[1], 1)
      case .addCurveToPoint:
        point(e.points[0], 2)
        point(e.points[1], 2)
        point(e.points[2], 1)
      case .closeSubpath: close()
      @unknown default: preconditionFailure("unexpected Core Graphics path element")
      }
    }
    close()
    precondition(count <= Int(Int16.max))
    var data = Data()
    data.le(UInt16(ends.count))
    data.le(UInt16(count))
    data.le(unit(box.width))
    for end in ends { data.le(end) }
    data.append(points)
    x = ox
    y = oy
    bytes = data
  }
}

private struct Instance: Hashable, Comparable {
  let shape: UInt16
  let x, y: Int32
  static func < (a: Self, b: Self) -> Bool { (a.x, a.y, a.shape) < (b.x, b.y, b.shape) }
  func write(_ data: inout Data) {
    data.le(shape)
    data.le(x)
    data.le(y)
  }
}

private struct Track {
  let rgb: UInt32
  let pitch: Int32
  let reference: Int
  let cells: ClosedRange<Int>
  var marks: [Int: [Instance]] = [:]

  init(rgb: UInt32, pitch: Double, reference: Int, maxFrame: Int, minS: Double, maxS: Double) {
    self.rgb = rgb
    self.pitch = unit(pitch)
    self.reference = reference
    let low = Int(floor(minS / pitch)) + (reference > 0 ? 1 - reference : 0)
    let high = Int(ceil(maxS / pitch)) + (reference > 0 ? maxFrame - reference : 0)
    cells = low...high
  }

  mutating func insert(shape: UInt16, x: Int32, y: Int32) {
    let local = (x % pitch + pitch) % pitch
    let cell = Int((x - local) / pitch)
    guard cells.contains(cell) else { return }
    marks[cell, default: []].append(Instance(shape: shape, x: local, y: y))
  }

  func write(_ data: inout Data) {
    let tiles = cells.map { (marks[$0] ?? []).sorted() }
    var common = Set(tiles[0])
    for tile in tiles.dropFirst() { common.formIntersection(tile) }
    var ids: [[Instance]: UInt16] = [:]
    var variants: [[Instance]] = []
    var indices: [UInt16] = []
    for tile in tiles {
      var included = common
      let diff = tile.filter { included.remove($0) == nil }
      if let id = ids[diff] {
        indices.append(id)
      } else {
        let id = UInt16(variants.count)
        ids[diff] = id
        variants.append(diff)
        indices.append(id)
      }
    }
    data.le(rgb)
    data.le(pitch)
    data.le(Int16(reference))
    data.le(Int16(cells.lowerBound))
    data.le(UInt16(cells.count))
    data.le(UInt16(variants.count))
    data.le(UInt16(common.count))
    for inst in common.sorted() { inst.write(&data) }
    for id in indices { data.le(id) }
    for variant in variants {
      data.le(UInt16(variant.count))
      for inst in variant { inst.write(&data) }
    }
  }
}

private struct Glyph {
  let shape: UInt16
  let x, y: Double
}

private struct TextKey: Hashable {
  let text, font: String
  let size, tracking, scale: Double
  let advances: Bool
  init(_ t: FilmText) {
    text = t.text
    font = t.font
    size = t.sizeMM
    tracking = t.trackingMM
    scale = t.hscale
    advances = t.scaleAdvances
  }
}

private struct Atlas {
  var tracks: [Track]
  var shapes: [Data] = [], shapeIDs: [Data: UInt16] = [:]
  var strings: [TextKey: [Glyph]] = [:]
  var discs: [Double: Glyph] = [:]

  mutating func register(_ path: CGPath) -> Glyph? {
    guard let shape = Shape(path) else { return nil }
    let id: UInt16
    if let existing = shapeIDs[shape.bytes] {
      id = existing
    } else {
      id = UInt16(shapes.count)
      shapes.append(shape.bytes)
      shapeIDs[shape.bytes] = id
    }
    return Glyph(shape: id, x: shape.x, y: shape.y)
  }

  /// Keep CoreText's original run positions and kerning. Separating glyphs here
  /// lets all frame numbers share the same ten contours in each printer face.
  mutating func glyphs(_ t: FilmText) -> [Glyph] {
    let key = TextKey(t)
    if let stored = strings[key] { return stored }
    let attrs: [NSAttributedString.Key: Any] = [
      NSAttributedString.Key(kCTFontAttributeName as String): CTFontCreateWithName(
        t.font as CFString, t.sizeMM, nil),
      NSAttributedString.Key(kCTKernAttributeName as String): t.trackingMM,
    ]
    let line = CTLineCreateWithAttributedString(
      NSAttributedString(string: t.text, attributes: attrs))
    var result: [Glyph] = []
    for run in (CTLineGetGlyphRuns(line) as? [CTRun] ?? []) {
      let n = CTRunGetGlyphCount(run)
      guard n > 0, let f = (CTRunGetAttributes(run) as NSDictionary)[kCTFontAttributeName] else {
        continue
      }
      let font = f as! CTFont
      var ids = [CGGlyph](repeating: 0, count: n)
      var positions = [CGPoint](repeating: .zero, count: n)
      CTRunGetGlyphs(run, CFRange(location: 0, length: n), &ids)
      CTRunGetPositions(run, CFRange(location: 0, length: n), &positions)
      var transform = CGAffineTransform(scaleX: t.hscale, y: -1)
      for i in 0..<n {
        if let path = CTFontCreatePathForGlyph(font, ids[i], &transform), let g = register(path) {
          result.append(
            Glyph(
              shape: g.shape, x: g.x + positions[i].x * (t.scaleAdvances ? t.hscale : 1),
              y: g.y - positions[i].y))
        }
      }
    }
    strings[key] = result
    return result
  }

  mutating func add(_ mark: FilmMark, to track: Int) {
    switch mark {
    case .text(let t):
      for g in glyphs(t) {
        tracks[track].insert(shape: g.shape, x: unit(t.s + g.x), y: unit(t.t + g.y))
      }
    case .circle(let s, let t, let r):
      if discs[r] == nil {
        discs[r] = register(
          CGPath(ellipseIn: CGRect(x: 0, y: 0, width: 2 * r, height: 2 * r), transform: nil))
      }
      if let g = discs[r] {
        tracks[track].insert(shape: g.shape, x: unit(s - r + g.x), y: unit(t - r + g.y))
      }
    case .poly(let p):
      guard p.count >= 6 else { return }
      let x = p[0]
      let y = p[1]
      var local = p
      for i in stride(from: 0, to: p.count, by: 2) {
        local[i] -= x
        local[i + 1] -= y
      }
      if let g = register(FilmGeometry.outline([.poly(local)]).cgPath) {
        tracks[track].insert(shape: g.shape, x: unit(x + g.x), y: unit(y + g.y))
      }
    }
  }
}

private func geometry(_ stock: Stock, _ format: FilmEdgeFormat, _ frame: Int) -> FilmGeometry {
  var r = FilmEdgeRequest()
  r.format = format
  r.frameNumber = frame
  r.stockID = stock.id
  r.edgeText = stock.edgeText(gauge: format.is120 ? "120" : "135")
  switch format {
  case .xpan: r.frame = PixelSize(width: 65000, height: 24000)
  case .f6x6:
    r.gate = .square
    r.frame = PixelSize(width: 56000, height: 56000)
  default: r.frame = PixelSize(width: 36000, height: 24000)
  }
  return FilmLayout.layout(r)!
}

private func shifted(_ mark: FilmMark, byY dy: Double) -> FilmMark {
  if dy == 0 { return mark }
  switch mark {
  case .text(var t):
    t.t += dy
    return .text(t)
  case .circle(let s, let t, let r): return .circle(s: s, t: t + dy, r: r)
  case .poly(var p):
    for i in stride(from: 1, to: p.count, by: 2) { p[i] += dy }
    return .poly(p)
  }
}

private func markingY(_ mark: FilmMark) -> Double {
  switch mark {
  case .text(let t): t.t
  case .circle(_, let t, _): t
  case .poly(let coords): coords[1]
  }
}

/// The site's Swift preview approximates CineStill with Kodak; SpektraLab's final
/// engine measures its two separate layouts (overscan.cpp, Edge135/120::CineStill).
private func cineStill(_ g: FilmGeometry, lower: Double, upper: Double) -> [FilmMark] {
  var marks: [FilmMark] = []
  let frame = g.request.frameNumber
  let name = g.request.edgeText
  func text(_ s: String, _ font: String, _ em: Double, _ scale: Double, _ x: Double, _ y: Double)
    -> Double
  {
    marks.append(
      .text(
        FilmText(text: s, font: font, sizeMM: em, s: x, t: y, hscale: scale, scaleAdvances: true)))
    return EdgeType.width(s, font: font, sizeMM: em, trackingMM: 0, hscale: scale)
  }
  if g.perforated {
    for k in Int(floor(lower / 38)) - 1...Int(ceil(upper / 38)) + 1 {
      let s = g.perfPhase + 6.34 + Double(k) * 38
      let n = String(frame + k)
      _ = text(n, "Menlo-Bold", 1.68 / 0.729, 1.28, s, g.filmW - 0.02)
      Face5x7.matrix(
        name, cap: 1.38, xscale: 1.16, bold: false, s0: s - 6.21, baseT: 1.64, out: &marks)
      let x = s + 18.59
      let y = g.filmW - 0.915
      var last = 0.0
      for (end, h) in [(0.37, 0.455), (0.80, 0.365), (1.08, 0.235), (1.50, 0.094)] {
        marks.append(
          .poly([x + last, y - h, x + end + 0.01, y - h, x + end + 0.01, y + h, x + last, y + h]))
        last = end
      }
      _ = text(n + "A", "Menlo-Bold", 1 / 0.729, 1.25, x + 1.75, g.filmW - 0.50)
    }
  } else {
    let seed = UInt64(UInt32(g.request.frameSeed)) ^ (UInt64(UInt32(g.request.cameraSeed)) << 32)
    var rng = SplitMix64(SplitMix64.stream(seed, .frame, 7))
    let pitch = 39.5
    let roll = rng.uni(0, pitch)
    _ = rng.uni()
    let start = frame - Int(ceil(roll / pitch))
    let top = g.topRecess > 0 ? max(1.2, g.gateT0 + g.topRecess - 0.85) : 1.66
    for j in Int(floor((lower + roll) / pitch)) - 1...Int(ceil((upper + roll) / pitch)) + 1
    where start + j >= 1 {
      let s = -roll + Double(j) * pitch
      let w = text(String(start + j), "HelveticaNeue", 0.92 / 0.714, 1.12, s, top)
      let x = s + w + 0.17
      let t = top - 0.5
      marks.append(.poly([x, t, x + 3.35, t - 0.58, x + 3.35, t + 0.58]))
    }
    let period = 66.6
    let offset = rng.uni(0, 66.6)
    let batch = rng.uni() < 0.5 ? "4789" : "4727"
    for j in Int(floor((lower + offset) / period)) - 1...Int(ceil((upper + offset) / period)) + 1 {
      let s = -offset + Double(j) * period
      let t = g.filmW - 0.43
      let w = text(batch, "HelveticaNeue", 1.15 / 0.714, 1.0, s, t)
      _ = text(name, "ArialNarrow", 1.15 / 0.716, 1.13, s + w + 25, t)
    }
  }
  return marks
}

private func captureProfile(_ stock: Stock, medium: Bool) -> Data {
  let maxFrame = medium ? 99 : 36
  let ref = medium ? 50 : 19
  let normal = geometry(stock, medium ? .f6x6 : .f135, ref)
  let rgb = medium ? stock.edgeLook.ink120 : stock.edgeLook.ink135
  let color =
    (UInt32((rgb.0 * 219.3).rounded()) << 16) | (UInt32((rgb.1 * 219.3).rounded()) << 8)
    | UInt32((rgb.2 * 219.3).rounded())
  // The camera's widest supported 6192×412 crop, plus a surrounding cell
  // for side rails and glyphs that cross a window boundary.
  let across = medium ? 56.0 : 24.0
  let along = medium ? 56.0 : 36.0
  let span = 6192.0 * across / 412.0
  let lower = along / 2 - span / 2 - 70
  let upper = along / 2 + span / 2 + 70
  func track(_ rgb: UInt32, _ pitch: Double, _ moving: Bool) -> Track {
    Track(
      rgb: rgb, pitch: pitch, reference: moving ? ref : 0, maxFrame: maxFrame, minS: lower,
      maxS: upper)
  }
  var tracks: [Track] = []
  let cinestill = stock.id == "cinestill_800t"
  if !medium {
    if stock.edgeLook.stripes135 {
      tracks += [track(0x397d4f, 38, false), track(0x97372d, 38, false)]
    }
    tracks.append(track(color, 38, true))
    tracks.append(track(0xf6f4f0, 4.75, false))
  } else if cinestill {
    tracks = [track(color, 39.5, true), track(color, 66.6, false)]
  } else if stock.edgeLook.k120 == .fuji {
    tracks = [track(color, 41.1, true)]
  } else {
    tracks = [track(color, 49.5, false), track(color, 58, true)]
  }
  var atlas = Atlas(tracks: tracks)
  let minS = tracks.map { Double($0.cells.lowerBound) * Double($0.pitch) / 10_000 }.min()! - 90
  let maxS = tracks.map { Double($0.cells.upperBound + 1) * Double($0.pitch) / 10_000 }.max()! + 90
  let g = FilmLayout.factoryStrip(normal, from: minS, to: maxS)
  let marks = cinestill ? cineStill(g, lower: minS, upper: maxS) : g.edge
  let printTrack = !medium && stock.edgeLook.stripes135 ? 2 : 0
  for mark in marks {
    if !medium && stock.edgeLook.stripes135, case .poly(let p) = mark, p.count == 8 {
      let ys = [p[1], p[3], p[5], p[7]]
      let lo = ys.min()!
      let hi = ys.max()!
      let edge = min((hi + lo) / 2, g.filmW - (hi + lo) / 2)
      if abs(edge - 2.83) < 0.001 && abs(hi - lo - 0.33) < 0.001 {
        for k in atlas.tracks[0].cells {
          let a = Double(k) * 38
          let b = a + 38
          atlas.add(.poly([a, lo, b, lo, b, hi, a, hi]), to: 0)
        }
        continue
      }
      if abs(edge - 3.73) < 0.001 && abs(hi - lo - 0.65) < 0.001 {
        atlas.add(mark, to: 1)
        continue
      }
    }
    let index = medium && tracks.count > 1 && markingY(mark) > g.filmW / 2 ? 1 : printTrack
    let yCorrection = medium && markingY(mark) > g.filmW / 2 ? 61 - g.filmW : 0
    atlas.add(shifted(mark, byY: yCorrection), to: index)
  }
  if !medium {
    var base = normal
    base.sLo = lower - 12
    base.sHi = upper + 12
    let i = tracks.count - 1
    var hole = CGMutablePath()
    base.holesPath.cgPath.applyWithBlock { item in
      let e = item.pointee
      switch e.type {
      case .moveToPoint: hole.move(to: e.points[0])
      case .addLineToPoint: hole.addLine(to: e.points[0])
      case .addQuadCurveToPoint: hole.addQuadCurve(to: e.points[1], control: e.points[0])
      case .addCurveToPoint:
        hole.addCurve(to: e.points[2], control1: e.points[0], control2: e.points[1])
      case .closeSubpath:
        hole.closeSubpath()
        if let shape = atlas.register(hole) {
          atlas.tracks[i].insert(shape: shape.shape, x: unit(shape.x), y: unit(shape.y))
        }
        hole = CGMutablePath()
      @unknown default: preconditionFailure("unexpected perforation contour")
      }
    }
  }
  var data = Data("GFE1".utf8)
  data.le(UInt16(medium ? 120 : 135))
  data.le(UInt16(atlas.shapes.count))
  data.le(UInt16(atlas.tracks.count))
  data.le(UInt16(maxFrame))
  let dims =
    medium
    ? [56.0, 56, 61, 2.5, 2.5, 0, 0, 0]
    : [
      36.0, 24, 35, 5.5, 5.5, normal.perf.pitch, normal.perf.along,
      normal.perf.edge + normal.perf.across / 2,
    ]
  for _ in 0..<2 { for mm in dims { data.le(unit(mm)) } }
  for shape in atlas.shapes { data.append(shape) }
  for track in atlas.tracks { track.write(&data) }
  return data
}

@main
private enum ExportFilmProfiles {
  private struct CatalogEntry: Encodable {
    let stock: String
    let supports120: Bool
  }

  static func main() throws {
    let args = CommandLine.arguments
    guard args.count == 3, let catalog = StockCatalog(contentsOf: URL(fileURLWithPath: args[1])) else {
      throw NSError(domain: "Cannot load the SpektraLab stock catalog", code: 1)
    }
    let directory = URL(fileURLWithPath: args[2], isDirectory: true)
    var manifest: [String: CatalogEntry] = [:]
    for stock in catalog.films where stock.isMade(in: .f135) {
      let supports120 = stock.isMade(in: .f6x6, keyholes: false)
      try captureProfile(stock, medium: false)
        .write(to: directory.appendingPathComponent(stock.id + ".g135"), options: .atomic)
      if supports120 {
        try captureProfile(stock, medium: true)
          .write(to: directory.appendingPathComponent(stock.id + ".g120"), options: .atomic)
      }
      manifest[stock.id] = CatalogEntry(stock: stock.name, supports120: supports120)
    }
    let encoder = JSONEncoder()
    encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
    try encoder.encode(manifest).write(to: directory.appendingPathComponent("profiles.json"), options: .atomic)
  }
}
