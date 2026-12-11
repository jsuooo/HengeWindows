// SPDX-License-Identifier: GPL-2.0-or-later
import SwiftUI
import UIKit
import MetalKit

/// Presents Neptune/DXMT GPU textures directly; uses the shared-buffer path
/// while firmware or the Windows display driver produces a CPU framebuffer.
struct WindowsMetalDisplay: UIViewRepresentable {
    var preferredFramesPerSecond = 30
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
        return view
    }
    func updateUIView(_ view: InputView, context: Context) {
        context.coordinator.requestedFramesPerSecond = preferredFramesPerSecond
        view.preferredFramesPerSecond = refreshRate
    }
    static func dismantleUIView(_ view: InputView, coordinator: Renderer) {
        view.isPaused = true
        view.delegate = nil
        view.releaseKeys()
    }

    final class InputView: MTKView {
        private var heldKeys = Set<UInt8>()
        override var canBecomeFirstResponder: Bool { true }
        func installInput() {
            let tap = UITapGestureRecognizer(target: self, action: #selector(handleGuestMouseClick(_:)))
            let right = UITapGestureRecognizer(target: self, action: #selector(handleGuestMouseClick(_:)))
            right.numberOfTouchesRequired = 2
            tap.require(toFail: right)
            let pan = UIPanGestureRecognizer(target: self, action: #selector(handleGuestMousePan(_:)))
            pan.maximumNumberOfTouches = 1
            addGestureRecognizer(tap); addGestureRecognizer(right); addGestureRecognizer(pan)
        }
        @objc private func handleGuestMouseClick(_ gesture: UITapGestureRecognizer) {
            _ = becomeFirstResponder()
            let button: UInt32 = gesture.numberOfTouchesRequired == 2 ? 2 : 1
            henge_windows_mouse(0, 0, button)
            henge_windows_mouse(0, 0, 0)
        }
        @objc private func handleGuestMousePan(_ gesture: UIPanGestureRecognizer) {
            _ = becomeFirstResponder()
            let p = gesture.translation(in: self)
            gesture.setTranslation(.zero, in: self)
            let scale = max(contentScaleFactor, 1)
            henge_windows_mouse(Int32(max(-2048, min(2048, p.x * scale))),
                                Int32(max(-2048, min(2048, p.y * scale))), 0)
        }
        override func pressesBegan(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
            for press in presses {
                if let key = press.key, let usage = UInt8(exactly: key.keyCode.rawValue) {
                    heldKeys.insert(usage); henge_windows_key(usage, 1)
                }
            }
        }
        override func pressesEnded(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
            for press in presses {
                if let key = press.key, let usage = UInt8(exactly: key.keyCode.rawValue) {
                    heldKeys.remove(usage); henge_windows_key(usage, 0)
                }
            }
        }
        override func pressesCancelled(_ presses: Set<UIPress>, with event: UIPressesEvent?) {
            releaseKeys()
        }
        override func didMoveToWindow() {
            super.didMoveToWindow()
            if window == nil { releaseKeys() }
        }
        func releaseKeys() {
            for usage in heldKeys { henge_windows_key(usage, 0) }
            heldKeys.removeAll()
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
