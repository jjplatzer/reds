import MetalKit

// Matches Instance in Keyboard.metal. Static geometry is uploaded once.
// Only the per-switch travel array and wheel angle vary between frames.
private struct Instance {
  var rect, color, region: Quad
  init(_ p: Point, _ size: Point, _ rgb: Int, _ kind: Int, index: Int = 0, region: Quad = .zero) {
    rect = Quad(p.x, p.y, size.x, size.y)
    color =
      Quad(Float(rgb >> 16), Float((rgb >> 8) & 255), Float(rgb & 255), Float(kind + index * 8))
      / Quad(255, 255, 255, 1)
    self.region = region
  }
}

final class Renderer {
  private let pipeline: MTLRenderPipelineState
  private let queue: MTLCommandQueue
  private let atlas: MTLTexture
  private let instances, indices: MTLBuffer
  private let caps: Range<Int>
  private let total, indexCount: Int

  init(device: MTLDevice, layout: Layout, metadata: Atlas, mask: Data, library: MTLLibrary) throws {
    let desc = MTLRenderPipelineDescriptor()
    desc.vertexFunction = library.makeFunction(name: "keyboardVertex")
    desc.fragmentFunction = library.makeFunction(name: "plastic")
    let attachment = desc.colorAttachments[0]!
    attachment.pixelFormat = .bgra8Unorm
    attachment.isBlendingEnabled = true
    attachment.sourceRGBBlendFactor = .sourceAlpha
    attachment.destinationRGBBlendFactor = .oneMinusSourceAlpha
    attachment.destinationAlphaBlendFactor = .oneMinusSourceAlpha
    pipeline = try device.makeRenderPipelineState(descriptor: desc)
    let w = Int(metadata.size.x)
    let h = Int(metadata.size.y)
    guard mask.count == w * h, layout.keys.count < 512,
      let q = device.makeCommandQueue(),
      let texture = device.makeTexture(
        descriptor: .texture2DDescriptor(
          pixelFormat: .r8Unorm, width: w, height: h, mipmapped: false))
    else { throw CocoaError(.fileReadCorruptFile) }
    queue = q
    atlas = texture
    mask.withUnsafeBytes { bytes in
      texture.replace(
        region: MTLRegionMake2D(0, 0, w, h), mipmapLevel: 0, withBytes: bytes.baseAddress!,
        bytesPerRow: w)
    }

    let colors = [
      "green": 0x0b5937, "ivory": 0xeee9d9, "blue": 0x36a5d5, "yellow": 0xffce14, "red": 0xbe303b,
    ]
    var objects = [Instance(.zero, layout.enclosure.size, 0x514f49, 0)]
    let wheel = layout.rotary
    objects.append(Instance(wheel.position, wheel.size, 0x171719, 1))
    for (i, key) in layout.keys.enumerated() {
      objects.append(
        Instance(
          key.position - Point(repeating: 0.08), key.size + Point(repeating: 0.16), 0x080808, 2,
          index: i))
    }
    let start = objects.count
    for (i, key) in layout.keys.enumerated() {
      objects.append(
        Instance(
          key.position, key.size, colors[key.material] ?? 0x888888, 3, index: i,
          region: Quad(key.crown.size.x, key.crown.size.y, key.crown.radius, key.crown.bow)))
    }
    caps = start..<objects.count
    for (i, key) in layout.keys.enumerated() {
      for ink in key.legends {
        guard let glyph = metadata.glyphs[ink.id] else { throw CocoaError(.fileReadCorruptFile) }
        let p = key.position + ink.inkCenter - ink.inkSize / 2
        objects.append(
          Instance(
            p, ink.inkSize, ink.color == "white" ? 0xfffef5 : 0x292831, 4, index: i, region: glyph.uv))
      }
    }
    total = objects.count
    // All caps share one subdivided grid. Rounded rim and dish elevations
    // are evaluated in the vertex stage in pitch units.
    var grid = [UInt16]()
    for y in 0..<24 {
      for x in 0..<24 {
        let i = UInt16(25 * y + x)
        grid.append(contentsOf: [i, i + 1, i + 25, i + 25, i + 1, i + 26])
      }
    }
    indexCount = grid.count
    guard let mesh = device.makeBuffer(bytes: grid, length: grid.count * 2),
      let data = device.makeBuffer(
        bytes: objects, length: objects.count * MemoryLayout<Instance>.stride)
    else { throw CocoaError(.fileReadUnknown) }
    indices = mesh
    instances = data
  }

  func draw(
    _ pass: MTLRenderPassDescriptor, size: Point, layout: Layout, travel: [Float], angle: Float,
    drawable: CAMetalDrawable? = nil
  ) {
    guard let command = queue.makeCommandBuffer(),
      let encoder = command.makeRenderCommandEncoder(descriptor: pass)
    else { return }
    var transform = layout.transform(size)
    var screen = Quad(size.x, size.y, angle, 0)
    encoder.setRenderPipelineState(pipeline)
    encoder.setVertexBuffer(instances, offset: 0, index: 0)
    encoder.setVertexBytes(&transform, length: 16, index: 1)
    encoder.setVertexBytes(&screen, length: 16, index: 2)
    travel.withUnsafeBytes { encoder.setVertexBytes($0.baseAddress!, length: $0.count, index: 3) }
    encoder.setFragmentTexture(atlas, index: 0)
    encoder.drawPrimitives(
      type: .triangleStrip, vertexStart: 0, vertexCount: 4, instanceCount: caps.lowerBound)
    encoder.drawIndexedPrimitives(
      type: .triangle, indexCount: indexCount, indexType: .uint16, indexBuffer: indices,
      indexBufferOffset: 0, instanceCount: caps.count, baseVertex: 0, baseInstance: caps.lowerBound)
    encoder.drawPrimitives(
      type: .triangleStrip, vertexStart: 0, vertexCount: 4, instanceCount: total - caps.upperBound,
      baseInstance: caps.upperBound)
    encoder.endEncoding()
    if let drawable { command.present(drawable) }
    command.commit()
    if drawable == nil { command.waitUntilCompleted() }
  }
}
