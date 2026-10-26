// Draws the window (SPEC 7.1, 12.1-12.8) with Metal: each frame takes one eye (the face tracker's, predicted to the
// frame's display), the screen as displayed, the scene's turn when it is kept level, and one motion time; the scene
// goes into a 4x multisampled picture (background, opaque nodes with depth, rain, translucent nodes back to front),
// which is resolved and copied to the screen with the drops on the glass over it.
import MadoverseWindowKit
import Metal
import MetalKit
import QuartzCore
import simd

/// What one frame is drawn from (set by the app on the main thread).
struct FrameInputs {
    var surface: Surface
    var eye: SIMD3<Double>
    var sceneTurn: simd_double3x3 = matrix_identity_double3x3   // level scene -> displayed W
    var motionTimeS: Double
    var motionOn = true
    var glassDropsOn = true
    var rainScale = 1.0
}

/// What the last frame was drawn with (for the processing view).
struct FrameReport {
    var gpuMs = 0.0
    var drops = 0
    var particles = 0
    var eye = SIMD3<Double>(0, 0, 0.4)
}

final class GPUScene {
    struct Node {
        var kind: SceneNodeKind
        var opaque: Bool
        var vertices: MTLBuffer?
        var indices: MTLBuffer?
        var indexCount: Int
        var texture: MTLTexture?
        var wrapU: Bool
        var centroid: SIMD3<Double>
        var worldToSource: simd_double3x3
    }
    let scene: BuiltScene
    var nodes: [Node] = []
    var bytes: Int = 0

    /// Uploads a built scene: buffers, and textures with their mip chains made on the GPU.
    init(_ scene: BuiltScene, device: MTLDevice, queue: MTLCommandQueue) throws {
        var kept = scene
        kept.textures = []   // the pictures are on the GPU; their bytes need not stay
        self.scene = kept
        var textures: [String: (MTLTexture, Bool)] = [:]
        guard let blit = queue.makeCommandBuffer() else { throw PackError("GPUの命令を作れません") }
        var staging: [MTLBuffer] = []
        for t in scene.textures {
            let img = t.image
            let levels = Int(log2(Double(max(img.width, img.height)))) + 1
            let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba8Unorm_srgb, width: img.width, height: img.height, mipmapped: levels > 1)
            d.usage = .shaderRead
            d.storageMode = .private
            guard let texture = device.makeTexture(descriptor: d),
                  let buffer = img.rgba.withUnsafeBytes({ device.makeBuffer(bytes: $0.baseAddress!, length: $0.count, options: .storageModeShared) })
            else { throw PackError("\(t.id) の画像をGPUに置けません（\(img.width)x\(img.height)）") }
            staging.append(buffer)
            let encoder = blit.makeBlitCommandEncoder()!
            encoder.copy(from: buffer, sourceOffset: 0, sourceBytesPerRow: img.width * 4, sourceBytesPerImage: img.width * img.height * 4,
                         sourceSize: MTLSize(width: img.width, height: img.height, depth: 1), to: texture, destinationSlice: 0, destinationLevel: 0,
                         destinationOrigin: MTLOrigin())
            if levels > 1 { encoder.generateMipmaps(for: texture) }
            encoder.endEncoding()
            textures[t.id] = (texture, t.wrapU)
            bytes += img.width * img.height * 4 * 4 / 3
        }
        blit.commit()
        blit.waitUntilCompleted()
        staging.removeAll()
        for n in scene.nodes {
            var node = Node(kind: n.kind, opaque: n.opaque, vertices: nil, indices: nil, indexCount: n.indices.count, texture: nil, wrapU: false,
                            centroid: n.centroid, worldToSource: n.worldToSource)
            if let id = n.texture, let (texture, wrap) = textures[id] {
                node.texture = texture
                node.wrapU = wrap
            }
            if !n.vertices.isEmpty {
                node.vertices = n.vertices.withUnsafeBytes { device.makeBuffer(bytes: $0.baseAddress!, length: $0.count) }
                node.indices = n.indices.withUnsafeBytes { device.makeBuffer(bytes: $0.baseAddress!, length: $0.count) }
                bytes += n.vertices.count * MemoryLayout<SceneVertex>.stride + n.indices.count * 4
            }
            nodes.append(node)
        }
    }
}

private struct NodeUniforms {
    var viewProjection: simd_float4x4
    var lightScale: SIMD4<Float>
    var hasTexture: Int32
    var opaqueNode: Int32
    var checkInside: Int32
    var unused: Int32 = 0
}

private struct BackgroundUniforms {
    var eye, corner, right, up: SIMD4<Float>
    var worldToSource0, worldToSource1, worldToSource2: SIMD4<Float>
    var lightScale: SIMD4<Float>
    var viewport: SIMD2<Float>
}

private struct GlassUniforms {
    var size: SIMD2<Float>
    var up: SIMD2<Float>
    var depthPx: Float
    var fade: Float
}

final class Renderer: NSObject, MTKViewDelegate {
    let device: MTLDevice
    let queue: MTLCommandQueue
    private let nodeOpaque: MTLRenderPipelineState
    private let nodeBlend: MTLRenderPipelineState
    private let background: MTLRenderPipelineState
    private let composite: MTLRenderPipelineState
    private let glass: MTLRenderPipelineState
    private let depthWrite: MTLDepthStencilState
    private let depthTest: MTLDepthStencilState
    private let depthNone: MTLDepthStencilState
    private let samplerClamp: MTLSamplerState
    private let samplerWrapU: MTLSamplerState
    private let samplerLinear: MTLSamplerState
    private let white: MTLTexture
    private let sampleCount = 4
    private var msaaColour: MTLTexture?
    private var msaaDepth: MTLTexture?
    private var picture: MTLTexture?
    private let inflight = DispatchSemaphore(value: 3)
    private var ring: [MTLBuffer] = []
    private var ringIndex = 0
    private let ringBytes = 512 * 1024

    var scene: GPUScene?
    private var lastGoodEye: SIMD3<Double>?
    /// Called on the main thread before each frame.
    var inputs: (() -> FrameInputs?)?
    private(set) var report = FrameReport()

    /// Why the last renderer could not be made (shown instead of the window).
    static var failure: String?

    init?(view: MTKView) {
        guard let device = view.device ?? MTLCreateSystemDefaultDevice(), let queue = device.makeCommandQueue() else {
            Renderer.failure = "このiPadではMetalが使えません"
            return nil
        }
        let library: MTLLibrary
        do { library = try device.makeLibrary(source: shaderSource, options: nil) } catch {
            Renderer.failure = "シェーダーをコンパイルできません：\(error.localizedDescription)"
            return nil
        }
        self.device = device
        self.queue = queue
        view.device = device
        view.colorPixelFormat = .bgra8Unorm_srgb
        view.depthStencilPixelFormat = .invalid
        view.framebufferOnly = true
        view.preferredFramesPerSecond = 60
        view.clearColor = MTLClearColor(red: 0.0070, green: 0.0070, blue: 0.0070, alpha: 1)

        let vd = MTLVertexDescriptor()
        vd.attributes[0].format = .float3
        vd.attributes[0].offset = MemoryLayout<SceneVertex>.offset(of: \.position)!
        vd.attributes[1].format = .float2
        vd.attributes[1].offset = MemoryLayout<SceneVertex>.offset(of: \.uv)!
        vd.attributes[2].format = .float4
        vd.attributes[2].offset = MemoryLayout<SceneVertex>.offset(of: \.colour)!
        for i in 0..<3 { vd.attributes[i].bufferIndex = 0 }
        vd.layouts[0].stride = MemoryLayout<SceneVertex>.stride

        func pipeline(_ vertex: String, _ fragment: String, sampleCount: Int, depth: Bool, blend: MTLBlendFactor?, vertexDescriptor: MTLVertexDescriptor? = nil) -> MTLRenderPipelineState? {
            let d = MTLRenderPipelineDescriptor()
            d.vertexFunction = library.makeFunction(name: vertex)
            d.fragmentFunction = library.makeFunction(name: fragment)
            d.vertexDescriptor = vertexDescriptor
            d.rasterSampleCount = sampleCount
            d.colorAttachments[0].pixelFormat = .bgra8Unorm_srgb
            d.depthAttachmentPixelFormat = depth ? .depth32Float : .invalid
            if let src = blend {
                let c = d.colorAttachments[0]!
                c.isBlendingEnabled = true
                c.rgbBlendOperation = .add
                c.alphaBlendOperation = .add
                c.sourceRGBBlendFactor = src
                c.sourceAlphaBlendFactor = src
                c.destinationRGBBlendFactor = .oneMinusSourceAlpha
                c.destinationAlphaBlendFactor = .oneMinusSourceAlpha
            }
            return try? device.makeRenderPipelineState(descriptor: d)
        }
        guard let nodeOpaque = pipeline("nodeVertex", "nodeFragment", sampleCount: sampleCount, depth: true, blend: nil, vertexDescriptor: vd),
              let nodeBlend = pipeline("nodeVertex", "nodeFragment", sampleCount: sampleCount, depth: true, blend: .one, vertexDescriptor: vd),
              let background = pipeline("fullscreenVertex", "backgroundFragment", sampleCount: sampleCount, depth: true, blend: nil),
              let composite = pipeline("fullscreenVertex", "compositeFragment", sampleCount: 1, depth: false, blend: nil),
              let glass = pipeline("glassVertex", "glassFragment", sampleCount: 1, depth: false, blend: .sourceAlpha)
        else {
            Renderer.failure = "描画の準備ができません"
            return nil
        }
        self.nodeOpaque = nodeOpaque
        self.nodeBlend = nodeBlend
        self.background = background
        self.composite = composite
        self.glass = glass

        func depthState(_ compare: MTLCompareFunction, write: Bool) -> MTLDepthStencilState {
            let d = MTLDepthStencilDescriptor()
            d.depthCompareFunction = compare
            d.isDepthWriteEnabled = write
            return device.makeDepthStencilState(descriptor: d)!
        }
        depthWrite = depthState(.greaterEqual, write: true)   // reversed depth: nearer is larger
        depthTest = depthState(.greaterEqual, write: false)
        depthNone = depthState(.always, write: false)

        func sampler(wrapU: Bool, mip: Bool) -> MTLSamplerState {
            let d = MTLSamplerDescriptor()
            d.minFilter = .linear
            d.magFilter = .linear
            d.mipFilter = mip ? .linear : .notMipmapped
            d.maxAnisotropy = mip ? 8 : 1
            d.sAddressMode = wrapU ? .repeat : .clampToEdge
            d.tAddressMode = .clampToEdge
            return device.makeSamplerState(descriptor: d)!
        }
        samplerClamp = sampler(wrapU: false, mip: true)
        samplerWrapU = sampler(wrapU: true, mip: true)
        samplerLinear = sampler(wrapU: false, mip: false)
        let w = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba8Unorm_srgb, width: 1, height: 1, mipmapped: false)
        white = device.makeTexture(descriptor: w)!
        white.replace(region: MTLRegionMake2D(0, 0, 1, 1), mipmapLevel: 0, withBytes: [UInt8](repeating: 255, count: 4), bytesPerRow: 4)
        for _ in 0..<3 { ring.append(device.makeBuffer(length: ringBytes, options: .storageModeShared)!) }
        super.init()
        view.delegate = self
    }

    func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {
        msaaColour = nil
        msaaDepth = nil
        picture = nil
    }

    private func targets(_ width: Int, _ height: Int) {
        if let p = picture, p.width == width, p.height == height { return }
        #if targetEnvironment(simulator)
        let transient: MTLStorageMode = .private
        #else
        let transient: MTLStorageMode = .memoryless
        #endif
        let c = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm_srgb, width: width, height: height, mipmapped: false)
        c.textureType = .type2DMultisample
        c.sampleCount = sampleCount
        c.usage = .renderTarget
        c.storageMode = transient
        msaaColour = device.makeTexture(descriptor: c)
        let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .depth32Float, width: width, height: height, mipmapped: false)
        d.textureType = .type2DMultisample
        d.sampleCount = sampleCount
        d.usage = .renderTarget
        d.storageMode = transient
        msaaDepth = device.makeTexture(descriptor: d)
        let p = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm_srgb, width: width, height: height, mipmapped: false)
        p.usage = [.renderTarget, .shaderRead]
        p.storageMode = .private
        picture = device.makeTexture(descriptor: p)
    }

    func draw(in view: MTKView) {
        guard let inputs = inputs?(), let drawable = view.currentDrawable else { return }
        let width = Int(view.drawableSize.width), height = Int(view.drawableSize.height)
        guard width > 0, height > 0 else { return }
        targets(width, height)
        guard let msaaColour, let msaaDepth, let picture else { return }
        inflight.wait()
        ringIndex = (ringIndex + 1) % ring.count
        let frameBuffer = ring[ringIndex]
        var ringOffset = 0
        guard let commands = queue.makeCommandBuffer() else { inflight.signal(); return }
        let started = CACurrentMediaTime()
        commands.addCompletedHandler { [weak self] buffer in
            self?.report.gpuMs = (buffer.gpuEndTime - buffer.gpuStartTime) * 1000
            self?.inflight.signal()
        }

        // An eye behind or at the glass cannot look through it: the last eye that could.
        var eye = inputs.eye
        let surface = inputs.surface
        var projection = windowProjection(surface, eye: eye)
        if projection == nil, let last = lastGoodEye, let p = windowProjection(surface, eye: last) {
            eye = last
            projection = p
        }
        if projection != nil { lastGoodEye = eye }
        let turn = turnAbout(inputs.sceneTurn, pivot: .zero)
        let back = inputs.sceneTurn.transpose
        let motion: MotionFrame? = scene.flatMap { s in
            s.scene.motion.map { evaluateMotion($0, timeS: inputs.motionTimeS, origin: s.scene.motionOrigin, rainScale: inputs.rainScale) }
        }
        let motionOn = inputs.motionOn && motion != nil
        let light = motionOn ? SIMD4<Float>(SIMD3<Float>(motion!.lightScale), 1) : SIMD4<Float>(1, 1, 1, 1)

        // 1. The scene, multisampled.
        let pass = MTLRenderPassDescriptor()
        pass.colorAttachments[0].texture = msaaColour
        pass.colorAttachments[0].resolveTexture = picture
        pass.colorAttachments[0].loadAction = .clear
        pass.colorAttachments[0].clearColor = view.clearColor
        pass.colorAttachments[0].storeAction = .multisampleResolve
        pass.depthAttachment.texture = msaaDepth
        pass.depthAttachment.loadAction = .clear
        pass.depthAttachment.clearDepth = 0   // reversed: 0 is infinitely far
        pass.depthAttachment.storeAction = .dontCare
        var particles = 0
        if let enc = commands.makeRenderCommandEncoder(descriptor: pass) {
            enc.setCullMode(.none)
            if let s = scene, let projection {
                let vp = (projection.viewProjection * turn).float
                for n in s.nodes where n.kind == .background {
                    var u = BackgroundUniforms(eye: SIMD4(SIMD3<Float>(back * eye), 0), corner: SIMD4(SIMD3<Float>(back * surface.a), 0),
                                               right: SIMD4(SIMD3<Float>(back * (surface.b - surface.a)), 0), up: SIMD4(SIMD3<Float>(back * (surface.c - surface.a)), 0),
                                               worldToSource0: SIMD4(SIMD3<Float>(n.worldToSource.columns.0), 0),
                                               worldToSource1: SIMD4(SIMD3<Float>(n.worldToSource.columns.1), 0),
                                               worldToSource2: SIMD4(SIMD3<Float>(n.worldToSource.columns.2), 0),
                                               lightScale: light, viewport: SIMD2(Float(width), Float(height)))
                    enc.setRenderPipelineState(background)
                    enc.setDepthStencilState(depthNone)
                    enc.setFragmentBytes(&u, length: MemoryLayout<BackgroundUniforms>.stride, index: 0)
                    enc.setFragmentTexture(n.texture ?? white, index: 0)
                    enc.setFragmentSamplerState(samplerWrapU, index: 0)
                    enc.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
                }
                func drawNode(_ n: GPUScene.Node) {
                    guard let vb = n.vertices, let ib = n.indices else { return }
                    var u = NodeUniforms(viewProjection: vp, lightScale: light, hasTexture: n.texture == nil ? 0 : 1, opaqueNode: n.opaque ? 1 : 0,
                                         checkInside: n.kind == .plane ? 1 : 0)
                    enc.setVertexBuffer(vb, offset: 0, index: 0)
                    enc.setVertexBytes(&u, length: MemoryLayout<NodeUniforms>.stride, index: 1)
                    enc.setFragmentBytes(&u, length: MemoryLayout<NodeUniforms>.stride, index: 1)
                    enc.setFragmentTexture(n.texture ?? white, index: 0)
                    enc.setFragmentSamplerState(n.wrapU ? samplerWrapU : samplerClamp, index: 0)
                    enc.drawIndexedPrimitives(type: .triangle, indexCount: n.indexCount, indexType: .uint32, indexBuffer: ib, indexBufferOffset: 0)
                }
                // 2. Opaque nodes with depth.
                enc.setRenderPipelineState(nodeOpaque)
                enc.setDepthStencilState(depthWrite)
                for n in s.nodes where n.kind != .background && n.opaque { drawNode(n) }
                // 2b. Particles: tested against the opaque nodes, under the translucent ones.
                enc.setRenderPipelineState(nodeBlend)
                enc.setDepthStencilState(depthTest)
                if motionOn, let m = motion, !m.particles.isEmpty {
                    let q = particleQuads(m.particles, faceW: s.scene.motionOrigin)
                    let vBytes = q.vertices.count * MemoryLayout<SceneVertex>.stride, iBytes = q.indices.count * 4
                    if ringOffset + vBytes + iBytes <= ringBytes {
                        q.vertices.withUnsafeBytes { _ = memcpy(frameBuffer.contents() + ringOffset, $0.baseAddress!, vBytes) }
                        q.indices.withUnsafeBytes { _ = memcpy(frameBuffer.contents() + ringOffset + vBytes, $0.baseAddress!, iBytes) }
                        var u = NodeUniforms(viewProjection: vp, lightScale: SIMD4(1, 1, 1, 1), hasTexture: 0, opaqueNode: 0, checkInside: 0)
                        enc.setVertexBuffer(frameBuffer, offset: ringOffset, index: 0)
                        enc.setVertexBytes(&u, length: MemoryLayout<NodeUniforms>.stride, index: 1)
                        enc.setFragmentBytes(&u, length: MemoryLayout<NodeUniforms>.stride, index: 1)
                        enc.setFragmentTexture(white, index: 0)
                        enc.setFragmentSamplerState(samplerClamp, index: 0)
                        enc.drawIndexedPrimitives(type: .triangle, indexCount: q.indices.count, indexType: .uint32, indexBuffer: frameBuffer,
                                                  indexBufferOffset: ringOffset + vBytes)
                        ringOffset += (vBytes + iBytes + 255) & ~255
                        particles = m.particles.count
                    }
                }
                // 3. Translucent nodes back to front from the eye, without depth writes.
                let translucent = s.nodes.filter { $0.kind != .background && !$0.opaque }
                    .sorted { simd_length_squared(turn.point($0.centroid) - eye) > simd_length_squared(turn.point($1.centroid) - eye) }
                for n in translucent { drawNode(n) }
            }
            enc.endEncoding()
        }

        // 4. To the screen, with the drops on the glass.
        var drops = 0
        let screen = MTLRenderPassDescriptor()
        screen.colorAttachments[0].texture = drawable.texture
        screen.colorAttachments[0].loadAction = .dontCare
        screen.colorAttachments[0].storeAction = .store
        if let enc = commands.makeRenderCommandEncoder(descriptor: screen) {
            enc.setRenderPipelineState(composite)
            enc.setFragmentTexture(picture, index: 0)
            enc.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
            if motionOn, inputs.glassDropsOn, let s = scene, let m = s.scene.motion, let g = m.glassDrops, g.enabled {
                let glassSurface = GlassSurface(surface: surface, id: "A")
                let f = evaluateGlassDrops(g, wind: m.wind, timeS: inputs.motionTimeS, surface: glassSurface, userScale: inputs.rainScale)
                let sx = Double(width) / glassSurface.widthMm, sy = Double(height) / glassSurface.heightMm, scale = 0.5 * (sx + sy)
                var data: [SIMD4<Float>] = []
                data.reserveCapacity(f.drops.count * 2)
                for d in f.drops {
                    var fl = SIMD2(d.flow.x * sx, d.flow.y * sy)
                    let l = simd_length(fl)
                    fl = l > 1e-9 ? fl / l : SIMD2(0, -1)
                    data.append(SIMD4(Float(d.xMm * sx), Float(d.yMm * sy), Float(d.radiusMm * scale), Float(d.stretch)))
                    data.append(SIMD4(Float(fl.x), Float(fl.y), Float(d.alpha), 0))
                }
                let bytes = data.count * MemoryLayout<SIMD4<Float>>.stride
                if !data.isEmpty, ringOffset + bytes <= ringBytes {
                    data.withUnsafeBytes { _ = memcpy(frameBuffer.contents() + ringOffset, $0.baseAddress!, bytes) }
                    var up = SIMD2(-glassSurface.gravity.x * sx, -glassSurface.gravity.y * sy)
                    let ul = simd_length(up)
                    up = ul > 1e-6 ? up / ul : SIMD2(0, 1)
                    var u = GlassUniforms(size: SIMD2(Float(width), Float(height)), up: SIMD2<Float>(up), depthPx: Float(glassDropVirtualDepthMm * scale), fade: 1)
                    enc.setRenderPipelineState(glass)
                    enc.setVertexBuffer(frameBuffer, offset: ringOffset, index: 0)
                    enc.setVertexBytes(&u, length: MemoryLayout<GlassUniforms>.stride, index: 1)
                    enc.setFragmentBytes(&u, length: MemoryLayout<GlassUniforms>.stride, index: 1)
                    enc.setFragmentTexture(picture, index: 0)
                    enc.setFragmentSamplerState(samplerLinear, index: 0)
                    enc.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4, instanceCount: f.drops.count)
                    drops = f.drops.count
                }
            }
            enc.endEncoding()
        }
        commands.present(drawable)
        commands.commit()
        report.drops = drops
        report.particles = particles
        report.eye = eye
        _ = started
    }
}
