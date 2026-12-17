import MetalKit
import UIKit

@main
final class App: UIResponder, UIApplicationDelegate {
  func application(
    _ application: UIApplication, configurationForConnecting session: UISceneSession,
    options: UIScene.ConnectionOptions
  ) -> UISceneConfiguration {
    let config = UISceneConfiguration(name: nil, sessionRole: session.role)
    config.delegateClass = Scene.self
    return config
  }
}

final class Scene: UIResponder, UIWindowSceneDelegate {
  var window: UIWindow?
  let controller = KeyboardController()
  func scene(
    _ scene: UIScene, willConnectTo session: UISceneSession, options: UIScene.ConnectionOptions
  ) {
    guard let scene = scene as? UIWindowScene else { return }
    let window = UIWindow(windowScene: scene)
    window.rootViewController = controller
    self.window = window
    window.makeKeyAndVisible()
  }
  func sceneDidBecomeActive(_ scene: UIScene) { controller.resume() }
  func sceneWillResignActive(_ scene: UIScene) { controller.suspend() }
}

final class KeyboardController: UIViewController, MTKViewDelegate {
  let link = Link()
  private let clicks = Clicks()
  private let label = UILabel()
  private var layout: Layout!
  private var renderer: Renderer!
  private var screen: MTKView!
  private var travel = [Float]()
  private var held = [Int]()
  private var contacts = [UITouch: Int]()
  private var wheel: UITouch?
  private var lastX: Float = 0
  private var rotation: Float = 0
  private var previous: Double = 0

  override var prefersStatusBarHidden: Bool { true }
  override var prefersHomeIndicatorAutoHidden: Bool { true }

  override func viewDidLoad() {
    super.viewDidLoad()
    view.backgroundColor = UIColor(white: 0.065, alpha: 1)
    guard let device = MTLCreateSystemDefaultDevice(), let library = device.makeDefaultLibrary()
    else { return }
    let screen = MTKView(frame: .zero, device: device)
    self.screen = screen
    screen.isMultipleTouchEnabled = true
    screen.isPaused = true
    screen.clearColor = MTLClearColorMake(0.065, 0.065, 0.065, 1)
    screen.translatesAutoresizingMaskIntoConstraints = false
    label.textColor = .lightGray
    label.font = .systemFont(ofSize: 10, weight: .medium)
    label.backgroundColor = UIColor.black.withAlphaComponent(0.42)
    label.layer.cornerRadius = 9
    label.clipsToBounds = true
    label.isUserInteractionEnabled = false
    label.textAlignment = .center
    label.translatesAutoresizingMaskIntoConstraints = false
    view.addSubview(screen)
    view.addSubview(label)
    let guide = view.safeAreaLayoutGuide
    NSLayoutConstraint.activate([
      screen.leadingAnchor.constraint(equalTo: view.leadingAnchor),
      screen.trailingAnchor.constraint(equalTo: view.trailingAnchor),
      screen.topAnchor.constraint(equalTo: view.topAnchor),
      screen.bottomAnchor.constraint(equalTo: view.bottomAnchor),
      label.trailingAnchor.constraint(equalTo: guide.trailingAnchor, constant: -8),
      label.topAnchor.constraint(equalTo: guide.topAnchor, constant: 6),
      label.heightAnchor.constraint(equalToConstant: 18),
      label.widthAnchor.constraint(lessThanOrEqualToConstant: 140),
    ])
    do {
      layout = try JSONDecoder().decode(Layout.self, from: resource("stars.json"))
      let atlas = try JSONDecoder().decode(Atlas.self, from: resource("gorton.json"))
      renderer = try Renderer(
        device: device, layout: layout, metadata: atlas, mask: resource(atlas.texture),
        library: library)
    } catch {
      label.text = error.localizedDescription
      return
    }
    travel = Array(repeating: 0, count: layout.keys.count)
    held = Array(repeating: 0, count: layout.keys.count)
    link.status = { [weak self] value in
      self?.label.text = "   ●  \(value)   "
      self?.label.textColor = self?.link.ready == true ? .systemMint : .lightGray
    }
    screen.delegate = self
    screen.isPaused = false
  }

  private func point(_ touch: UITouch) -> Point {
    let p = touch.location(in: screen)
    let size = screen.bounds.size
    let pixels = screen.drawableSize
    return layout.boardPoint(
      Point(Float(p.x), Float(p.y)), bounds: Point(Float(size.width), Float(size.height)),
      drawable: Point(Float(pixels.width), Float(pixels.height)))
  }

  override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
    guard renderer != nil else { return }
    for touch in touches.sorted(by: { $0.timestamp < $1.timestamp }) {
      let p = point(touch)
      if let i = layout.hit(p) {
        contacts[touch] = i
        held[i] += 1
        if held[i] == 1 {
          clicks.play(release: false)
          link.send("key " + layout.keys[i].id)
          // Even a tap shorter than a refresh must show travel.
          travel[i] = max(travel[i], 0.55)
        }
        screen.isPaused = false
      } else if wheel == nil {
        let d = p - layout.rotary.position
        if d.x >= 0 && d.x < layout.rotary.size.x && d.y >= -0.22
          && d.y < layout.rotary.size.y + 0.22
        {
          wheel = touch
          lastX = p.x
        }
      }
    }
  }

  override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) {
    guard let wheel, touches.contains(wheel) else { return }
    let dx = point(wheel).x - lastX
    let steps = Int(dx / 0.115)
    guard steps != 0 else { return }
    lastX += Float(steps) * 0.115
    rotation += Float(steps) * 1.3
    for _ in 0..<min(12, abs(steps)) { link.send(steps > 0 ? "wheel 1" : "wheel -1") }
    clicks.play(release: true)
    screen.isPaused = false
  }

  private func end(_ touches: Set<UITouch>) {
    for touch in touches {
      if wheel === touch { wheel = nil }
      guard let i = contacts.removeValue(forKey: touch) else { continue }
      held[i] -= 1
      if held[i] == 0 {
        clicks.play(release: true)
        screen.isPaused = false
      }
    }
  }
  override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) { end(touches) }
  override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) { end(touches) }
  func resume() {
    guard renderer != nil else { return }
    screen.isPaused = false
    link.start()
  }
  func suspend() {
    link.stop()
    clicks.stop()
    wheel = nil
    contacts.removeAll()
    for i in held.indices {
      held[i] = 0
      travel[i] = 0
    }
    screen?.isPaused = true
  }

  func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) { view.isPaused = false }
  func draw(in view: MTKView) {
    guard let pass = view.currentRenderPassDescriptor, let drawable = view.currentDrawable else {
      return
    }
    let now = CACurrentMediaTime()
    let delta = Float(min(now - previous, 1.0 / 60))
    previous = now
    var moving = false
    for i in held.indices {
      let target: Float = held[i] > 0 ? 1 : 0
      let diff = target - travel[i]
      travel[i] += max(-delta * 14, min(delta * 22, diff))
      if abs(target - travel[i]) < 0.001 { travel[i] = target } else { moving = true }
    }
    let size = view.drawableSize
    renderer.draw(
      pass, size: Point(Float(size.width), Float(size.height)), layout: layout, travel: travel,
      angle: rotation, drawable: drawable)
    if !moving { view.isPaused = true }
  }
}
