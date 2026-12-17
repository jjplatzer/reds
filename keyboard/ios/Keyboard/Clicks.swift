import AVFoundation

// Short hammer impulse, spring and damped case resonance. Precompute both
// transients once. An ambient session respects mute and other audio.
final class Clicks {
  private let engine = AVAudioEngine()
  private let players = (0..<8).map { _ in AVAudioPlayerNode() }
  private var next = 0
  private var samples = [AVAudioPCMBuffer]()

  init() {
    try? AVAudioSession.sharedInstance().setCategory(.ambient)
    let format = AVAudioFormat(standardFormatWithSampleRate: 48000, channels: 1)!
    for player in players {
      engine.attach(player)
      engine.connect(player, to: engine.mainMixerNode, format: format)
    }
    for release in [false, true] {
      let sample = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: 3000)!
      sample.frameLength = sample.frameCapacity
      for i in 0..<Int(sample.frameLength) {
        let t = Double(i) / 48000
        let phase = 2 * Double.pi * t * (release ? 1.47 : 1)
        let impact = Double.random(in: -1...1) * (exp(-870 * t) + 0.4 * exp(-1250 * abs(t - 0.004)))
        let ring = sin(phase * 740) * exp(-142 * t) + 0.5 * sin(phase * 3110) * exp(-240 * t)
        sample.floatChannelData![0][i] = Float((impact + 0.38 * ring) * (release ? 0.19 : 0.34))
      }
      samples.append(sample)
    }
  }

  func play(release: Bool) {
    if !engine.isRunning { do { try engine.start() } catch { return } }
    let player = players[next]
    next = (next + 1) % players.count
    player.scheduleBuffer(samples[release ? 1 : 0], at: nil, options: .interrupts)
    if !player.isPlaying { player.play() }
  }
  func stop() { engine.pause() }
}
