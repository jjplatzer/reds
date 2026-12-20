import Foundation

typealias Point = SIMD2<Float>
typealias Quad = SIMD4<Float>

struct Layout: Decodable {
  struct Legend: Decodable {
    let id, color: String
    let inkCenter, inkSize: Point
  }
  struct Crown: Decodable {
    let size: Point
    let radius, bow: Float
  }
  struct Key: Decodable {
    let crown: Crown
    let id, material: String
    let position, size: Point
    let legends: [Legend]
  }
  struct Body: Decodable { let size: Point }
  struct Wheel: Decodable { let position, size: Point }
  let enclosure: Body
  let rotary: Wheel
  let keys: [Key]

  func boardPoint(_ touch: Point, bounds: Point, drawable: Point) -> Point {
    let t = transform(drawable)
    return (touch * drawable / bounds - Point(t.x, t.y)) / t.z
  }

  func hit(_ p: Point) -> Int? {
    keys.firstIndex { key in
      let d = p - key.position
      return d.x >= 0 && d.y >= 0 && d.x < key.size.x && d.y < key.size.y
    }
  }

  // Shared by rendering and touch handling. Pitch is uniform in both axes.
  func transform(_ size: Point) -> Quad {
    let ratio = size / enclosure.size
    let pitch = min(ratio.x, ratio.y)
    let margin = (size - enclosure.size * pitch) / 2
    return Quad(margin.x, margin.y, pitch, pitch)
  }
}

struct Atlas: Decodable {
  let texture: String
  struct Glyph: Decodable { let uv: Quad }
  let size: SIMD2<Int32>
  let glyphs: [String: Glyph]
}

func resource(_ name: String) throws -> Data {
  guard let url = Bundle.main.url(forResource: name, withExtension: nil) else {
    throw CocoaError(.fileNoSuchFile)
  }
  return try Data(contentsOf: url, options: .mappedIfSafe)
}
