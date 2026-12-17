import Foundation
import Network

// usbmuxd terminates on the device loopback interface. Never advertise over
// Bonjour or accept keyboard sessions from the surrounding LAN.
final class Link {
  var status: (String) -> Void = { _ in }
  private var listener: NWListener?
  private var peer: NWConnection?
  private var input = Data()
  private(set) var ready = false
  private var heartbeat: Timer?
  private var lastReply = 0.0
  private var outstanding = 0

  func start() {
    guard listener == nil else { return }
    let tcp = NWProtocolTCP.Options()
    tcp.noDelay = true
    let parameters = NWParameters(tls: nil, tcp: tcp)
    parameters.requiredLocalEndpoint = .hostPort(host: "127.0.0.1", port: 9876)
    do {
      let server = try NWListener(using: parameters)
      listener = server
      server.newConnectionHandler = { [weak self, weak server] connection in
        guard let self, self.listener === server else {
          connection.cancel()
          return
        }
        self.accept(connection)
      }
      server.stateUpdateHandler = { [weak self, weak server] state in
        guard let self, self.listener === server else { return }
        if case .failed = state {
          self.stop()
          self.status("USB listener unavailable")
        }
      }
      server.start(queue: .main)
      status("Waiting for REDS · USB")
    } catch { status("USB listener unavailable") }
  }

  func stop() {
    listener?.cancel()
    listener = nil
    disconnect()
  }

  private func disconnect() {
    peer?.cancel()
    peer = nil
    heartbeat?.invalidate()
    heartbeat = nil
    input.removeAll()
    outstanding = 0
    ready = false
    status("Waiting for REDS · USB")
  }

  private func accept(_ connection: NWConnection) {
    guard peer == nil else {
      connection.cancel()
      return
    }
    peer = connection
    lastReply = ProcessInfo.processInfo.systemUptime
    heartbeat = Timer.scheduledTimer(withTimeInterval: 3, repeats: true) { [weak self] _ in
      guard let self else { return }
      if ProcessInfo.processInfo.systemUptime - self.lastReply > 9 {
        self.disconnect()
      } else {
        self.send("ping")
      }
    }
    connection.start(queue: .main)
    receive(connection)
  }

  func send(_ line: String) {
    guard ready, let connection = peer else { return }
    // Never queue touches across sessions or grow a backlog on a stuck cable.
    guard outstanding < 32 else {
      disconnect()
      return
    }
    outstanding += 1
    connection.send(
      content: Data((line + "\n").utf8),
      completion: .contentProcessed { [weak self] error in
        guard let self, self.peer === connection else { return }
        self.outstanding -= 1
        if error != nil { self.disconnect() }
      })
  }

  private func receive(_ connection: NWConnection) {
    connection.receive(minimumIncompleteLength: 1, maximumLength: 512) {
      [weak self] bytes, _, done, error in
      guard let self, self.peer === connection else { return }
      if let bytes { self.input.append(bytes) }
      while let end = self.input.firstIndex(of: 10) {
        let line = String(decoding: self.input[..<end], as: UTF8.self)
        self.input.removeSubrange(...end)
        if !self.ready && line == "REDS/1" {
          self.ready = true
          self.send("READY/1")
        } else if self.ready && line.hasPrefix("pane ") {
          self.status(String(line.dropFirst(5)))
        } else if line != "pong" || !self.ready {
          self.disconnect()
          return
        }
        self.lastReply = ProcessInfo.processInfo.systemUptime
      }
      if done || error != nil || self.input.count > 512 {
        self.disconnect()
      } else {
        self.receive(connection)
      }
    }
  }
}
