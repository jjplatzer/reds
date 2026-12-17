import AppKit
// macOS host smoke test of the actual Metal renderer, with no simulator.
import MetalKit

func data(_ file: String) throws -> Data { try Data(contentsOf: URL(fileURLWithPath: file)) }
let layout = try JSONDecoder().decode(Layout.self, from: data("generated/fonts/stars.json"))
let info = try JSONDecoder().decode(Atlas.self, from: data("generated/fonts/gorton.json"))
precondition(layout.keys.count == 84 && info.glyphs.count == 49)
for (i, key) in layout.keys.enumerated() {
  precondition(layout.hit(key.position + key.size / 2) == i)
}
precondition(layout.hit(layout.rotary.position) == nil)
for points in [Point(1024, 1366), Point(1366, 1024), Point(744, 1133), Point(512.25, 768)] {
  let pixels = Point((points.x * 2).rounded(), (points.y * 2).rounded())
  let t = layout.transform(pixels)
  let extent = layout.enclosure.size * t.z
  precondition(t.z == t.w && min(t.x, t.y) >= -0.001 && min(t.x, t.y) < 0.001)
  precondition(
    abs(extent.x + 2 * t.x - pixels.x) < 0.001 && abs(extent.y + 2 * t.y - pixels.y) < 0.001)
  for (i, key) in layout.keys.enumerated() {
    for fraction: Float in [0.02, 0.5, 0.98] {
      let p = key.position + key.size * fraction
      let screenPoint: Point = Point(t.x, t.y) + p * t.z
      let touch: Point = screenPoint * points / pixels
      let roundTrip = layout.boardPoint(touch, bounds: points, drawable: pixels)
      precondition(simd_distance(p, roundTrip) < 0.0001 && layout.hit(roundTrip) == i)
    }
  }
}
let device = MTLCreateSystemDefaultDevice()!
let lib = try device.makeLibrary(
  source: String(contentsOfFile: "ios/Keyboard/Keyboard.metal", encoding: .utf8), options: nil)
let renderer = try Renderer(
  device: device, layout: layout, metadata: info, mask: data("generated/fonts/gorton.r8"),
  library: lib)
let width = 1572
let height = 1504
let desc = MTLTextureDescriptor.texture2DDescriptor(
  pixelFormat: .bgra8Unorm, width: width, height: height, mipmapped: false)
desc.usage = .renderTarget
desc.storageMode = .shared
let texture = device.makeTexture(descriptor: desc)!
let pass = MTLRenderPassDescriptor()
let target = pass.colorAttachments[0]!
target.texture = texture
target.loadAction = .clear
target.storeAction = .store
func render(_ amount: Float) -> [UInt8] {
  var travel = [Float](repeating: 0, count: layout.keys.count)
  travel[1] = amount
  renderer.draw(
    pass, size: Point(Float(width), Float(height)), layout: layout, travel: travel, angle: 0)
  var pixels = [UInt8](repeating: 0, count: width * height * 4)
  texture.getBytes(
    &pixels, bytesPerRow: width * 4, from: MTLRegionMake2D(0, 0, width, height), mipmapLevel: 0)
  return pixels
}
let pixels = render(0)
precondition(pixels != render(1))
precondition(pixels == render(0))
let provider = CGDataProvider(data: Data(pixels) as CFData)!
let image = CGImage(
  width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: width * 4,
  space: CGColorSpaceCreateDeviceRGB(),
  bitmapInfo: [
    .byteOrder32Little, CGBitmapInfo(rawValue: CGImageAlphaInfo.premultipliedFirst.rawValue),
  ], provider: provider, decode: nil, shouldInterpolate: false, intent: .defaultIntent)!
try NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:])!.write(
  to: URL(fileURLWithPath: "generated/preview.png"))
