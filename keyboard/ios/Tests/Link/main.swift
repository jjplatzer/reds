import Foundation

let link = Link()
var connected = false
link.status = { ready in
  connected = ready
  if ready {
    link.send("key A")
    link.send("wheel 1")
    DispatchQueue.main.asyncAfter(deadline: .now() + 4) {
      link.stop()
      exit(connected ? 1 : 0)
    }
  }
}
link.start()
DispatchQueue.main.asyncAfter(deadline: .now() + 15) { exit(1) }
dispatchMain()
