.PHONY: assets test preview link-test
assets:
	go -C tools run ./font
	go -C tools run ./layout
test: assets
	go -C tools test -count=1 ./...

preview: assets
	xcrun swiftc ios/Keyboard/Layout.swift ios/Keyboard/Renderer.swift ios/Tests/main.swift -o generated/preview
	./generated/preview

link-test:
	mkdir -p generated
	xcrun swiftc ios/Keyboard/Link.swift ios/Tests/Link/main.swift -o generated/link-test
	@set -e; ./generated/link-test & pid=$$!; trap 'kill $$pid 2>/dev/null || true' EXIT; sleep 1; REDS_LINK_TEST=1 go -C tools test -count=1 -run TestSwiftListener ./usb; wait $$pid
