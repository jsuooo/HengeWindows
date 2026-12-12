// SPDX-License-Identifier: GPL-2.0-or-later
import SwiftUI
import UIKit
import MetalKit
import GameController

/// Presents Neptune/DXMT GPU textures directly; uses the shared-buffer path
/// while firmware or the Windows display driver produces a CPU framebuffer.
struct WindowsMetalDisplay: UIViewRepresentable {
    var preferredFramesPerSecond = 30
    var capturePointer = false
    var focusRequest = 0
    var inputEnabled = true
    var consoleKeyboard = false
    var onKeyEvent: ((String) -> Void)?
    private var refreshRate: Int {
        let requested = [15, 30, 60].contains(preferredFramesPerSecond) ? preferredFramesPerSecond : 30
        return ProcessInfo.processInfo.isLowPowerModeEnabled ? min(requested, 30) : requested
    }
    func makeCoordinator() -> Renderer { Renderer() }
    func makeUIView(context: Context) -> InputView {
        let view = InputView(frame: .zero, device: MTLCreateSystemDefaultDevice())
        view.colorPixelFormat = .bgra8Unorm
        view.clearColor = MTLClearColorMake(0, 0, 0, 1)
        view.framebufferOnly = true
        view.preferredFramesPerSecond = refreshRate
        view.enableSetNeedsDisplay = false
        view.isPaused = false
        view.delegate = context.coordinator
        context.coordinator.requestedFramesPerSecond = preferredFramesPerSecond
        context.coordinator.configure(view)
        view.installInput()
        view.capturePointer = capturePointer
        view.inputEnabled = inputEnabled
        view.consoleKeyboard = consoleKeyboard
        view.onKeyEvent = onKeyEvent
        view.focusRequest = focusRequest
        return view
    }
    func updateUIView(_ view: InputView, context: Context) {
        context.coordinator.requestedFramesPerSecond = preferredFramesPerSecond
        view.preferredFramesPerSecond = refreshRate
        view.capturePointer = capturePointer
        view.inputEnabled = inputEnabled
        view.consoleKeyboard = consoleKeyboard
        view.onKeyEvent = onKeyEvent
        view.focusRequest = focusRequest
    }
    static func dismantleUIView(_ view: InputView, coordinator: Renderer) {
        view.isPaused = true
        view.delegate = nil
        view.stopInput()
    }

    final class InputView: MTKView {
        private static weak var activeInput: InputView?
        private var heldKeys = Set<UInt8>()
        private var mice: [GCMouse] = []
        private var keyboard: GCKeyboard?
        private var observers: [NSObjectProtocol] = []
        private var buttons: UInt32 = 0
        private var restX: Float = 0, restY: Float = 0, restWheel: Float = 0
        private var hoverPoint: CGPoint?
        private var pointerInside = false
        private var guestFocused = false
        private var suppressEscapeUntilRelease = false
        private var receivedKeys = 0
        var onKeyEvent: ((String) -> Void)?
        var inputEnabled = true {
            didSet {
                guard inputEnabled != oldValue else { return }
                if inputEnabled { restoreGuestFocus() }
                else { releaseKeys(); PointerLock.set(false) }
            }
        }
        var consoleKeyboard = false {
            willSet {
                if newValue != consoleKeyboard { releaseKeys() }
            }
        }
        var capturePointer = false {
            didSet {
                if capturePointer != oldValue && Self.activeInput === self { updatePointerLock() }
            }
        }
        var focusRequest = 0 {
            didSet {
                if focusRequest != oldValue { focusGuest() }
            }
        }
        override var canBecomeFirstResponder: Bool { true }
        func installInput() {
            let tap = UITapGestureRecognizer(target: self, action: #selector(handleGuestMouseClick(_:)))
            let right = UITapGestureRecognizer(target: self, action: #selector(handleGuestMouseClick(_:)))
            right.numberOfTouchesRequired = 2
            tap.require(toFail: right)
            let pan = UIPanGestureRecognizer(target: self, action: #selector(handleGuestMousePan(_:)))
            pan.maximumNumberOfTouches = 1
            for gesture in [tap, right, pan] as [UIGestureRecognizer] {
                gesture.allowedTouchTypes = [NSNumber(value: UITouch.TouchType.direct.rawValue)]
            }
            addGestureRecognizer(tap); addGestureRecognizer(right); addGestureRecognizer(pan)

            let pointerType = [NSNumber(value: UITouch.TouchType.indirectPointer.rawValue)]
            let hover = UIHoverGestureRecognizer(target: self, action: #selector(handlePointerHover(_:)))
            let drag = UIPanGestureRecognizer(target: self, action: #selector(handlePointerDrag(_:)))
            drag.maximumNumberOfTouches = 1
            let click = UITapGestureRecognizer(target: self, action: #selector(handlePointerClick(_:)))
            let secondary = UITapGestureRecognizer(target: self, action: #selector(handlePointerClick(_:)))
            secondary.buttonMaskRequired = .secondary
            for gesture in [hover, drag, click, secondary] as [UIGestureRecognizer] {
                gesture.allowedTouchTypes = pointerType
                addGestureRecognizer(gesture)
            }
            let scroll = UIPanGestureRecognizer(target: self, action: #selector(handlePointerScroll(_:)))
            scroll.allowedScrollTypesMask = .all
            scroll.allowedTouchTypes = []
            addGestureRecognizer(scroll)
        }
        @objc private func handleGuestMouseClick(_ gesture: UITapGestureRecognizer) {
            focusGuest()
            click(gesture.numberOfTouchesRequired == 2 ? 2 : 1)
        }
        @objc private func handleGuestMousePan(_ gesture: UIPanGestureRecognizer) {
            if gesture.state == .began { focusGuest() }
            moveFromPan(gesture)
        }
        @objc private func handlePointerHover(_ gesture: UIHoverGestureRecognizer) {
            let point = gesture.location(in: self)
            pointerInside = (gesture.state == .began || gesture.state == .changed) && bounds.contains(point)
            guard pointerInside, mice.isEmpty, acceptsInput, buttons == 0 else {
                hoverPoint = nil
                return
            }
            if let last = hoverPoint, gesture.state == .changed {
                movePointer(x: point.x - last.x, y: point.y - last.y)
            }
            hoverPoint = point
        }
        @objc private func handlePointerClick(_ gesture: UITapGestureRecognizer) {
            let wasFocused = acceptsInput
            focusGuest()
            // Raw mouse callbacks may have arrived while the guest was unfocused.
            // UIKit's click still restores capture in that case.
            if mice.isEmpty || !wasFocused {
                click(gesture.buttonMaskRequired == .secondary ? 2 : 1)
            }
        }
        @objc private func handlePointerDrag(_ gesture: UIPanGestureRecognizer) {
            guard mice.isEmpty else { return }
            switch gesture.state {
            case .began:
                focusGuest()
                hoverPoint = nil
                button(1, down: true)
                moveFromPan(gesture)
            case .changed:
                moveFromPan(gesture)
            case .ended, .cancelled, .failed:
                button(1, down: false)
            default: break
            }
        }
        @objc private func handlePointerScroll(_ gesture: UIPanGestureRecognizer) {
            guard mice.isEmpty, acceptsInput else { return }
            scrollWheel(Float(gesture.translation(in: self).y) / 10)
            gesture.setTranslation(.zero, in: self)
        }
        private func click(_ mask: UInt32) {
            guard acceptsInput else { return }
            henge_windows_mouse(0, 0, buttons | mask)
            henge_windows_mouse(0, 0, buttons)
        }
        private func moveFromPan(_ gesture: UIPanGestureRecognizer) {
            let translation = gesture.translation(in: self)
            gesture.setTranslation(.zero, in: self)
            movePointer(x: translation.x, y: translation.y)
        }
        private func movePointer(x: CGFloat, y: CGFloat) {
            guard acceptsInput else { return }
            let scale = max(contentScaleFactor, 1)
            moveMouse(dx: Float(x * scale), dy: Float(y * scale))
        }
        private func moveMouse(dx: Float, dy: Float) {
            guard acceptsInput, dx.isFinite, dy.isFinite else { return }
            restX += dx
            restY += dy
            let x = restX.rounded(), y = restY.rounded()
            restX -= x
            restY -= y
            if x != 0 || y != 0 {
                henge_windows_mouse(Int32(max(-2048, min(2048, x))),
                                    Int32(max(-2048, min(2048, y))), buttons)
            }
        }
        private func scrollWheel(_ motion: Float) {
            guard acceptsInput, motion.isFinite else { return }
            restWheel += motion
            let ticks = max(-127, min(127, restWheel.rounded()))
            restWheel -= ticks
            if ticks != 0 { henge_windows_mouse_wheel(Int32(ticks), buttons) }
        }
        override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
            sendPresses(presses, pressed: true)
        }
        override func pressesEnded(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
            sendPresses(presses, pressed: false)
        }
        private func sendPresses(_ presses: Set<UIPress>, pressed: Bool) {
            // UIKit can deliver an entire chord as one unordered set.
            let usages = presses.compactMap { press -> UInt8? in
                guard let key = press.key else { return nil }
                return UInt8(exactly: key.keyCode.rawValue)
            }.sorted { a, b in
                let am = (0xe0...0xe7).contains(a), bm = (0xe0...0xe7).contains(b)
                return am == bm ? a < b : (pressed ? am : !am)
            }
            for usage in usages { key(usage, pressed: pressed) }
        }
        override func pressesCancelled(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
            releaseKeys()
        }
        override func didMoveToWindow() {
            super.didMoveToWindow()
            if window == nil { stopInput() } else { startInput() }
        }
        override func resignFirstResponder() -> Bool {
            let wasFirstResponder = isFirstResponder
            let resigned = super.resignFirstResponder()
            if resigned && wasFirstResponder && Self.activeInput === self {
                releaseKeys()
                PointerLock.set(false)
            }
            return resigned
        }
        private var acceptsInput: Bool {
            Self.activeInput === self && guestFocused && inputEnabled && window != nil
                && window?.windowScene?.activationState == .foregroundActive
                && UIApplication.shared.applicationState == .active
        }
        private func focusGuest() {
            guard Self.activeInput === self else { return }
            guestFocused = true
            restoreGuestFocus()
        }
        private func restoreGuestFocus() {
            guard acceptsInput else { return }
            if !isFirstResponder { _ = becomeFirstResponder() }
            updatePointerLock()
        }
        private func blurGuest() {
            guestFocused = false
            pointerInside = false
            releaseKeys()
            updatePointerLock()
        }
        private func updatePointerLock() {
            PointerLock.set(capturePointer && acceptsInput && !mice.isEmpty)
        }
        private func key(_ usage: UInt8, pressed: Bool) {
            if pressed {
                receivedKeys += 1
                let route = acceptsInput ? (consoleKeyboard ? "UEFI console" : "USB keyboard") : "Capture input required"
                onKeyEvent?("Key events \(receivedKeys) · \(route)")
            }
            // UIKit and GameController may both report Escape. Keep it out of
            // the guest until it is released, even if capture is reacquired.
            if usage == 0x29 && suppressEscapeUntilRelease {
                if !pressed { suppressEscapeUntilRelease = false }
                return
            }
            guard acceptsInput else { return }
            if pressed && usage == 0x29 &&
                (heldKeys.contains(0xe0) || heldKeys.contains(0xe4)) &&
                (heldKeys.contains(0xe2) || heldKeys.contains(0xe6)) {
                suppressEscapeUntilRelease = true
                blurGuest()
                // Keep the UIKit responder so it can deliver Escape's key-up.
                return
            }
            if pressed {
                guard heldKeys.insert(usage).inserted else { return }
                if consoleKeyboard { sendConsoleKey(usage) }
                else { henge_windows_key(usage, 1) }
            } else if heldKeys.remove(usage) != nil && !consoleKeyboard {
                henge_windows_key(usage, 0)
            }
        }
        private func sendConsoleKey(_ usage: UInt8) {
            let shifted = heldKeys.contains(0xe1) || heldKeys.contains(0xe5)
            let control = heldKeys.contains(0xe0) || heldKeys.contains(0xe4)
            let navigation: [UInt8: String] = [
                0x28: "\r", 0x29: "\u{1b}", 0x2a: "\u{8}", 0x2b: "\t", 0x2c: " ",
                0x4a: "\u{1b}[H", 0x4b: "\u{1b}[5~", 0x4c: "\u{1b}[3~",
                0x4d: "\u{1b}[F", 0x4e: "\u{1b}[6~", 0x4f: "\u{1b}[C",
                0x50: "\u{1b}[D", 0x51: "\u{1b}[B", 0x52: "\u{1b}[A", 0x58: "\r"
            ]
            let text: String
            if let special = navigation[usage] { text = special }
            else if (4...29).contains(usage) {
                let value = control ? usage - 3 : usage + (shifted ? 61 : 93)
                text = String(UnicodeScalar(value))
            } else if (30...39).contains(usage) {
                let digits = Array(shifted ? "!@#$%^&*()" : "1234567890")
                text = String(digits[Int(usage - 30)])
            } else if (45...56).contains(usage) {
                let symbols = Array(shifted ? #"_+{}|~:"~<>?"# : #"-=[]\#;'`,./"#)
                text = String(symbols[Int(usage - 45)])
            } else { return }
            let bytes = Array(text.utf8)
            bytes.withUnsafeBytes { buffer in
                _ = henge_windows_serial_input(buffer.baseAddress?.assumingMemoryBound(to: CChar.self), buffer.count)
            }
        }
        private func startInput() {
            guard Self.activeInput !== self else { return }
            Self.activeInput?.stopInput()
            Self.activeInput = self
            GCMouse.mice().forEach(attachMouse)
            attachKeyboard()
            let center = NotificationCenter.default
            observers.append(center.addObserver(forName: .GCMouseDidConnect, object: nil, queue: .main) { [weak self] note in
                if let mouse = note.object as? GCMouse { self?.attachMouse(mouse) }
            })
            observers.append(center.addObserver(forName: .GCMouseDidDisconnect, object: nil, queue: .main) { [weak self] note in
                guard let self, let mouse = note.object as? GCMouse else { return }
                self.clearMouse(mouse)
                self.mice.removeAll { $0 === mouse }
                self.releaseKeys()
                self.updatePointerLock()
            })
            for notification in [NSNotification.Name.GCKeyboardDidConnect, .GCKeyboardDidDisconnect] {
                observers.append(center.addObserver(forName: notification, object: nil, queue: .main) { [weak self] _ in
                    self?.releaseKeys()
                    self?.suppressEscapeUntilRelease = false
                    self?.attachKeyboard()
                })
            }
            observers.append(center.addObserver(forName: UIApplication.willResignActiveNotification, object: nil, queue: .main) { [weak self] _ in
                self?.releaseKeys()
                self?.suppressEscapeUntilRelease = false
                PointerLock.set(false)
            })
            observers.append(center.addObserver(forName: UIApplication.didBecomeActiveNotification, object: nil, queue: .main) { [weak self] _ in
                self?.restoreGuestFocus()
            })
            observers.append(center.addObserver(forName: UIWindow.didBecomeKeyNotification, object: nil, queue: .main) { [weak self] note in
                guard let self, let window = note.object as? UIWindow, window === self.window else { return }
                self.restoreGuestFocus()
            })
            observers.append(center.addObserver(forName: UIWindow.didResignKeyNotification, object: nil, queue: .main) { [weak self] note in
                guard let self, let window = note.object as? UIWindow, window === self.window else { return }
                self.releaseKeys()
                PointerLock.set(false)
            })
            // SwiftUI can attach the view before the presentation can accept
            // a first responder. Raw device events have their own focus gate.
            focusGuest()
            DispatchQueue.main.async { [weak self] in self?.restoreGuestFocus() }
        }
        func stopInput() {
            guard Self.activeInput === self else { return }
            blurGuest()
            observers.forEach(NotificationCenter.default.removeObserver)
            observers.removeAll()
            mice.forEach(clearMouse); mice.removeAll()
            keyboard?.keyboardInput?.keyChangedHandler = nil
            keyboard = nil
            suppressEscapeUntilRelease = false
            Self.activeInput = nil
        }
        private func attachKeyboard() {
            keyboard?.keyboardInput?.keyChangedHandler = nil
            keyboard = GCKeyboard.coalesced
            keyboard?.handlerQueue = .main
            keyboard?.keyboardInput?.keyChangedHandler = { [weak self] _, _, code, pressed in
                if let usage = UInt8(exactly: code.rawValue) { self?.key(usage, pressed: pressed) }
            }
        }
        private func attachMouse(_ mouse: GCMouse) {
            guard let input = mouse.mouseInput, !mice.contains(where: { $0 === mouse }) else { return }
            if mice.isEmpty && acceptsInput { releaseKeys() }
            mice.append(mouse)
            if acceptsInput { updatePointerLock() }
            mouse.handlerQueue = .main
            input.mouseMovedHandler = { [weak self] _, dx, dy in
                self?.moveMouse(dx: dx, dy: -dy)
            }
            input.leftButton.pressedChangedHandler = { [weak self] _, _, down in self?.button(1, down: down) }
            input.rightButton?.pressedChangedHandler = { [weak self] _, _, down in self?.button(2, down: down) }
            input.middleButton?.pressedChangedHandler = { [weak self] _, _, down in self?.button(4, down: down) }
            // On iPadOS raw vertical wheel motion is on the first axis,
            // positive downward. USB HID wheel units are positive upward.
            input.scroll.xAxis.valueChangedHandler = { [weak self] _, vertical in
                self?.scrollWheel(-vertical)
            }
        }
        private func button(_ mask: UInt32, down: Bool) {
            if down && !acceptsInput && pointerInside { focusGuest() }
            guard acceptsInput else { return }
            if down { buttons |= mask } else { buttons &= ~mask }
            henge_windows_mouse(0, 0, buttons)
        }
        private func clearMouse(_ mouse: GCMouse) {
            mouse.mouseInput?.mouseMovedHandler = nil
            mouse.mouseInput?.leftButton.pressedChangedHandler = nil
            mouse.mouseInput?.rightButton?.pressedChangedHandler = nil
            mouse.mouseInput?.middleButton?.pressedChangedHandler = nil
            mouse.mouseInput?.scroll.xAxis.valueChangedHandler = nil
        }
        func releaseKeys() {
            if !consoleKeyboard {
                for usage in heldKeys { henge_windows_key(usage, 0) }
            }
            heldKeys.removeAll()
            buttons = 0
            hoverPoint = nil
            restX = 0; restY = 0; restWheel = 0
            henge_windows_mouse(0, 0, 0)
        }
    }

    final class Renderer: NSObject, MTKViewDelegate {
        var requestedFramesPerSecond = 30
        private var queue: MTLCommandQueue?
        private var pipeline: MTLRenderPipelineState?
        private var cursorPipeline: MTLRenderPipelineState?
        private var cursorTextures: [MTLTexture?] = [nil, nil, nil]
        private var cursorBytes = [UInt8](repeating: 0, count: 64 * 64 * 4)
        private var buffers: [MTLBuffer?] = [nil, nil, nil]
        private var textures: [MTLTexture?] = [nil, nil, nil]
        private var rowBytes = [0, 0, 0]
        private var next = 0
        private let slots = DispatchSemaphore(value: 3)
        private static let shader = """
        #include <metal_stdlib>
        using namespace metal;
        struct Out { float4 position [[position]]; float2 uv; };
        vertex Out boot_vertex(uint id [[vertex_id]], constant float4 &transform [[buffer(0)]]) {
            const float2 pos[6] = { float2(-1,1), float2(-1,-1), float2(1,-1),
                                    float2(-1,1), float2(1,-1), float2(1,1) };
            const float2 uv[6] = { float2(0,0), float2(0,1), float2(1,1),
                                   float2(0,0), float2(1,1), float2(1,0) };
            Out o; o.position = float4(pos[id] * transform.xy + transform.zw, 0, 1); o.uv = uv[id]; return o;
        }
        fragment float4 boot_fragment(Out in [[stage_in]], texture2d<float> screen [[texture(0)]]) {
            constexpr sampler s(coord::normalized, address::clamp_to_edge, filter::linear);
            return float4(screen.sample(s, in.uv).rgb, 1.0);
        }
        fragment float4 cursor_fragment(Out in [[stage_in]], texture2d<float> cursor [[texture(0)]]) {
            constexpr sampler s(coord::normalized, address::clamp_to_edge, filter::nearest);
            return cursor.sample(s, in.uv);
        }
        """
        func configure(_ view: MTKView) {
            guard let device = view.device else {
                HengeLog.log("windows-metal", "No Metal device available")
                return
            }
            queue = device.makeCommandQueue()
            do {
                let lib = try device.makeLibrary(source: Self.shader, options: nil)
                let desc = MTLRenderPipelineDescriptor()
                desc.vertexFunction = lib.makeFunction(name: "boot_vertex")
                desc.fragmentFunction = lib.makeFunction(name: "boot_fragment")
                desc.colorAttachments[0].pixelFormat = view.colorPixelFormat
                pipeline = try device.makeRenderPipelineState(descriptor: desc)
                desc.fragmentFunction = lib.makeFunction(name: "cursor_fragment")
                let blend = desc.colorAttachments[0]!
                blend.isBlendingEnabled = true
                blend.sourceRGBBlendFactor = .sourceAlpha
                blend.destinationRGBBlendFactor = .oneMinusSourceAlpha
                blend.sourceAlphaBlendFactor = .one
                blend.destinationAlphaBlendFactor = .oneMinusSourceAlpha
                cursorPipeline = try device.makeRenderPipelineState(descriptor: desc)
                HengeLog.log("windows-metal", "GPU: \(device.name); shared-buffer framebuffer presentation")
            } catch {
                HengeLog.log("windows-metal", "Pipeline error: \(error)")
            }
        }
        func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {}
        func draw(in view: MTKView) {
            // Recheck while drawing so a Control Center power-mode change is
            // reflected even when SwiftUI's guest status has not changed.
            let requested = [15, 30, 60].contains(requestedFramesPerSecond) ? requestedFramesPerSecond : 30
            let refresh = ProcessInfo.processInfo.isLowPowerModeEnabled ? min(requested, 30) : requested
            if view.preferredFramesPerSecond != refresh { view.preferredFramesPerSecond = refresh }
            guard let device = view.device, let pipeline, let queue,
                  slots.wait(timeout: .now()) == .success else { return }
            var committed = false
            defer { if !committed { slots.signal() } }
            var frame = WinRamfb()
            guard henge_windows_frame_info(&frame) == 1 else { return }
            let i = next
            let w = Int(frame.width), h = Int(frame.height)
            let format: MTLPixelFormat = frame.fourcc == 0x34324258 ? .rgba8Unorm : .bgra8Unorm
            let screen: MTLTexture
            if let raw = henge_windows_copy_metal_texture(&frame) {
                let object = Unmanaged<AnyObject>.fromOpaque(raw).takeRetainedValue()
                guard let texture = object as? MTLTexture else { return }
                screen = texture
            } else {
                if textures[i]?.width != w || textures[i]?.height != h || textures[i]?.pixelFormat != format {
                    let alignment = max(device.minimumLinearTextureAlignment(for: format), 1)
                    let stride = ((w * 4 + alignment - 1) / alignment) * alignment
                    let desc = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: format,
                        width: w, height: h, mipmapped: false)
                    desc.usage = .shaderRead
                    desc.storageMode = .shared
                    desc.cpuCacheMode = .writeCombined
                    guard let buffer = device.makeBuffer(length: stride * h,
                        options: [.storageModeShared, .cpuCacheModeWriteCombined]),
                          let texture = buffer.makeTexture(descriptor: desc, offset: 0, bytesPerRow: stride) else {
                        return
                    }
                    buffers[i] = buffer
                    textures[i] = texture
                    rowBytes[i] = stride
                }
                guard let buffer = buffers[i], let texture = textures[i],
                      henge_windows_frame_blit(&frame, buffer.contents(), buffer.length, rowBytes[i]) == 1 else { return }
                screen = texture
            }
            guard let drawable = view.currentDrawable, let pass = view.currentRenderPassDescriptor,
                  let command = queue.makeCommandBuffer(),
                  let encoder = command.makeRenderCommandEncoder(descriptor: pass) else { return }
            let guestAspect = Float(w) / Float(h)
            let hostAspect = Float(view.drawableSize.width / max(view.drawableSize.height, 1))
            var scale = SIMD2<Float>(1, 1)
            if hostAspect > guestAspect { scale.x = guestAspect / hostAspect }
            else { scale.y = hostAspect / guestAspect }
            var transform = SIMD4<Float>(scale.x, scale.y, 0, 0)
            encoder.setRenderPipelineState(pipeline)
            encoder.setVertexBytes(&transform, length: MemoryLayout<SIMD4<Float>>.stride, index: 0)
            encoder.setFragmentTexture(screen, index: 0)
            encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 6)
            var position = [Int32](repeating: 0, count: 4)
            let hasCursor = cursorBytes.withUnsafeMutableBytes { bytes in
                position.withUnsafeMutableBufferPointer { p in
                    henge_windows_copy_cursor(bytes.baseAddress, bytes.count, p.baseAddress)
                }
            } == 1
            if hasCursor, let cursorPipeline {
                if cursorTextures[i] == nil {
                    let desc = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm,
                        width: 64, height: 64, mipmapped: false)
                    desc.storageMode = .shared; desc.usage = .shaderRead
                    cursorTextures[i] = device.makeTexture(descriptor: desc)
                }
                if let cursor = cursorTextures[i] {
                    cursorBytes.withUnsafeBytes { bytes in
                        cursor.replace(region: MTLRegionMake2D(0, 0, 64, 64), mipmapLevel: 0,
                            withBytes: bytes.baseAddress!, bytesPerRow: 256)
                    }
                    let x = (Float(position[0]) - Float(position[2]) + 32) / Float(w) * 2 - 1
                    let y = 1 - (Float(position[1]) - Float(position[3]) + 32) / Float(h) * 2
                    var cursorTransform = SIMD4<Float>(scale.x * 64 / Float(w), scale.y * 64 / Float(h),
                        scale.x * x, scale.y * y)
                    encoder.setRenderPipelineState(cursorPipeline)
                    encoder.setVertexBytes(&cursorTransform, length: MemoryLayout<SIMD4<Float>>.stride, index: 0)
                    encoder.setFragmentTexture(cursor, index: 0)
                    encoder.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 6)
                }
            }
            encoder.endEncoding()
            command.present(drawable)
            let available = slots
            command.addCompletedHandler { _ in available.signal() }
            // Advance only after submitting: a skipped frame must not wrap the
            // ring around onto a buffer that the GPU is still reading.
            committed = true
            next = (next + 1) % textures.count
            command.commit()
        }
    }
}
