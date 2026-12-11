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
        return view
    }
    func updateUIView(_ view: InputView, context: Context) {
        context.coordinator.requestedFramesPerSecond = preferredFramesPerSecond
        view.preferredFramesPerSecond = refreshRate
        view.capturePointer = capturePointer
    }
    static func dismantleUIView(_ view: InputView, coordinator: Renderer) {
        view.isPaused = true
        view.delegate = nil
        view.stopInput()
    }

    final class InputView: MTKView {
        private static weak var activeInput: InputView?
        private var keyEvents = 0
        private var mouseEvents = 0
        static var inputStatus: String {
            guard let view = activeInput else { return "Input display not attached" }
            let focus = view.acceptsInput ? "Captured" : "Tap Capture input"
            let keyboard = view.keyboard == nil ? "UIKit fallback" : "Connected"
            return "\(focus) • Keyboard: \(keyboard) • Mice: \(view.mice.count) • Keys: \(view.keyEvents) • Mouse: \(view.mouseEvents)"
        }
        static func captureInput() {
            guard let view = activeInput, view.window != nil else { return }
            _ = view.becomeFirstResponder()
        }
        private var heldKeys = Set<UInt8>()
        private var mice: [GCMouse] = []
        private var keyboard: GCKeyboard?
        private var observers: [NSObjectProtocol] = []
        private var buttons: UInt32 = 0
        private var restX: Float = 0, restY: Float = 0, restWheel: Float = 0
        var capturePointer = false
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
        }
        @objc private func handleGuestMouseClick(_ gesture: UITapGestureRecognizer) {
            _ = becomeFirstResponder()
            mouseEvents += 1
            let button: UInt32 = gesture.numberOfTouchesRequired == 2 ? 2 : 1
            henge_windows_mouse(0, 0, buttons | button)
            henge_windows_mouse(0, 0, buttons)
        }
        @objc private func handleGuestMousePan(_ gesture: UIPanGestureRecognizer) {
            _ = becomeFirstResponder()
            mouseEvents += 1
            let p = gesture.translation(in: self)
            gesture.setTranslation(.zero, in: self)
            let scale = max(contentScaleFactor, 1)
            henge_windows_mouse(Int32(max(-2048, min(2048, p.x * scale))),
                                Int32(max(-2048, min(2048, p.y * scale))), buttons)
        }
        override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
            // Mouse clicks are indirectPointer touches, excluded by the
            // finger-only gestures. They must still be able to acquire focus.
            _ = becomeFirstResponder()
            super.touchesBegan(touches, with: event)
        }
        override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
            // Some iPad keyboards are detected by GameController but still
            // deliver keys through UIKit. key() deduplicates both routes.
            sendPresses(presses, pressed: true)
        }
        override func pressesEnded(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
            // Some iPad keyboards are detected by GameController but still
            // deliver keys through UIKit. key() deduplicates both routes.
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
            if Self.activeInput === self {
                releaseKeys()
                PointerLock.set(false)
            }
            return super.resignFirstResponder()
        }
        override func becomeFirstResponder() -> Bool {
            let focused = super.becomeFirstResponder()
            if focused { PointerLock.set(capturePointer) }
            return focused
        }
        private var acceptsInput: Bool {
            Self.activeInput === self && isFirstResponder && UIApplication.shared.applicationState == .active
        }
        private func key(_ usage: UInt8, pressed: Bool) {
            guard acceptsInput else { return }
            if pressed && usage == 0x29 &&
                (heldKeys.contains(0xe0) || heldKeys.contains(0xe4)) &&
                (heldKeys.contains(0xe2) || heldKeys.contains(0xe6)) {
                _ = resignFirstResponder() // Ctrl+Alt+Esc releases capture.
                return
            }
            if pressed {
                if heldKeys.insert(usage).inserted { keyEvents += 1; henge_windows_key(usage, 1) }
            } else if heldKeys.remove(usage) != nil { henge_windows_key(usage, 0) }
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
            })
            for notification in [NSNotification.Name.GCKeyboardDidConnect, .GCKeyboardDidDisconnect] {
                observers.append(center.addObserver(forName: notification, object: nil, queue: .main) { [weak self] _ in
                    self?.releaseKeys(); self?.attachKeyboard()
                })
            }
            observers.append(center.addObserver(forName: UIApplication.willResignActiveNotification, object: nil, queue: .main) { [weak self] _ in
                self?.releaseKeys(); PointerLock.set(false)
            })
            observers.append(center.addObserver(forName: UIApplication.didBecomeActiveNotification, object: nil, queue: .main) { [weak self] _ in
                if let self, self.isFirstResponder { PointerLock.set(self.capturePointer) }
            })
            _ = becomeFirstResponder()
        }
        func stopInput() {
            guard Self.activeInput === self else { return }
            releaseKeys()
            PointerLock.set(false)
            observers.forEach(NotificationCenter.default.removeObserver)
            observers.removeAll()
            mice.forEach(clearMouse); mice.removeAll()
            keyboard?.keyboardInput?.keyChangedHandler = nil
            keyboard = nil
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
            mice.append(mouse)
            mouse.handlerQueue = .main
            input.mouseMovedHandler = { [weak self] _, dx, dy in
                guard let self, self.acceptsInput, dx.isFinite, dy.isFinite else { return }
                self.mouseEvents += 1
                self.restX += dx; self.restY -= dy
                let x = self.restX.rounded(), y = self.restY.rounded()
                self.restX -= x; self.restY -= y
                henge_windows_mouse(Int32(max(-2048, min(2048, x))), Int32(max(-2048, min(2048, y))), self.buttons)
            }
            input.leftButton.pressedChangedHandler = { [weak self] _, _, down in self?.button(1, down: down) }
            input.rightButton?.pressedChangedHandler = { [weak self] _, _, down in self?.button(2, down: down) }
            input.middleButton?.pressedChangedHandler = { [weak self] _, _, down in self?.button(4, down: down) }
            // On iPadOS raw vertical wheel motion is on the first axis,
            // positive downward. USB HID wheel units are positive upward.
            input.scroll.xAxis.valueChangedHandler = { [weak self] _, vertical in
                guard let self, self.acceptsInput, vertical.isFinite else { return }
                self.restWheel -= vertical
                let ticks = max(-127, min(127, self.restWheel.rounded()))
                self.restWheel -= ticks
                if ticks != 0 { henge_windows_mouse_wheel(Int32(ticks), self.buttons) }
            }
        }
        private func button(_ mask: UInt32, down: Bool) {
            guard acceptsInput else { return }
            mouseEvents += 1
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
            for usage in heldKeys { henge_windows_key(usage, 0) }
            heldKeys.removeAll()
            buttons = 0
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

