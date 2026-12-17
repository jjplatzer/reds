STROKE ?= 480
PHOTO ?= $(HOME)/Downloads/stars_keyboard.png
.PHONY: font test layout fit
font:
	go -C tools run ./font -sfd ../assets/fonts/GortonDigital.sfd -ff ../assets/fonts/generateStrokes-native.ff -padding 2 -stroke $(STROKE)
	go -C tools run ./layout -reflow -atlas ../generated/fonts/gorton.json -out ../generated/fonts
test: font
	go -C tools test -count=1 ./...
layout: STROKE = 420
layout: font
	go -C tools run ./layout -image "$(PHOTO)" -atlas ../generated/fonts/gorton.json
fit:
	go -C tools run ./fit -image "$(PHOTO)"

.PHONY: preview
preview: font
	xcrun swiftc ios/Keyboard/Layout.swift ios/Keyboard/Renderer.swift ios/Tests/main.swift -o generated/preview
	./generated/preview

.PHONY: link-test
link-test:
	mkdir -p generated
	xcrun swiftc ios/Keyboard/Link.swift ios/Tests/Link/main.swift -o generated/link-test
	@set -e; ./generated/link-test & pid=$$!; trap 'kill $$pid 2>/dev/null || true' EXIT; sleep 1; REDS_LINK_TEST=1 go -C tools test -count=1 -run TestSwiftListener ./usb; wait $$pid
