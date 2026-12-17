import Foundation

let link = Link()
link.status = { title in
  if title == "Test pane" {
    link.send("key A")
    link.send("wheel 1")
    DispatchQueue.main.asyncAfter(deadline: .now() + 4) {
      link.stop()
      exit(0)
    }
  }
}
link.start()
DispatchQueue.main.asyncAfter(deadline: .now() + 15) { exit(1) }
dispatchMain()
