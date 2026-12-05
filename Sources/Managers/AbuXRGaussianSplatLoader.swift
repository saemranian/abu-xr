import Foundation
import CoreGraphics
import simd
import Metal
import RealityKit
#if canImport(USDKit)
import USDKit
#endif

public enum AbuXRSplatLoaderError: LocalizedError {
    case invalidMagicHeader
    case emptySplatCloud
    case corruptedBufferSize(expected: Int, actual: Int)
    case invalidSplatAttributes
    case invalidArchive
    case unsupportedDeviceGPU

    public var errorDescription: String? {
        switch self {
        case .invalidMagicHeader:
            return "Invalid ABUGSPL1 binary splat buffer header."
        case .emptySplatCloud:
            return "Gaussian Splat buffer contains 0 splats."
        case let .corruptedBufferSize(expected, actual):
            return "Corrupted splat buffer size (expected \(expected) bytes, got \(actual) bytes)."
        case .invalidSplatAttributes:
            return "Splat USDZ requires position, scale, rotation, opacity, and spherical harmonics attributes."
        case .invalidArchive:
            return "Invalid uncompressed USDZ splat archive."
        case .unsupportedDeviceGPU:
            return "Native 3D Gaussian Splats require an iPhone/iPad running iOS 27+ on Apple Silicon (Apple7+ GPU)."
        }
    }
}

public struct AbuXRSplatBuffers: Sendable {
    public let splatCount: Int
    public let positions: [SIMD3<Float>]
    public let scales: [SIMD3<Float>]
    public let rotationsWXYZ: [SIMD4<Float>]
    public let opacities: [Float]
    public let sphericalHarmonics0: [SIMD3<Float>]
}

public enum AbuXRGaussianSplatLoader {
    @inline(__always)
    private static func sanitizeFinite(_ value: Float, fallback: Float = 0.0) -> Float {
        value.isFinite ? value : fallback
    }

    @inline(__always)
    private static func sanitizeScale(_ s: SIMD3<Float>) -> SIMD3<Float> {
        SIMD3<Float>(
            max(1e-5, min(10.0, sanitizeFinite(s.x, fallback: 0.005))),
            max(1e-5, min(10.0, sanitizeFinite(s.y, fallback: 0.005))),
            max(1e-5, min(10.0, sanitizeFinite(s.z, fallback: 0.005)))
        )
    }

    @inline(__always)
    private static func sanitizeQuaternionWXYZ(_ q: SIMD4<Float>) -> SIMD4<Float> {
        let clean = SIMD4<Float>(
            sanitizeFinite(q.x, fallback: 1.0),
            sanitizeFinite(q.y, fallback: 0.0),
            sanitizeFinite(q.z, fallback: 0.0),
            sanitizeFinite(q.w, fallback: 0.0)
        )
        let lenSq = simd_length_squared(clean)
        guard lenSq.isFinite, lenSq > 1e-12 else {
            return SIMD4<Float>(1.0, 0.0, 0.0, 0.0)
        }
        return clean / sqrt(lenSq)
    }

    public static func decodeBinarySplatBuffer(_ data: Data) throws -> AbuXRSplatBuffers {
        guard data.count >= 16 else {
            throw AbuXRSplatLoaderError.invalidMagicHeader
        }
        let version = data.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 8, as: UInt32.self).littleEndian }
        guard data.prefix(8).elementsEqual("ABUGSPL1".utf8), version == 1 else {
            throw AbuXRSplatLoaderError.invalidMagicHeader
        }

        let splatCount: Int = data.withUnsafeBytes { raw in
            Int(raw.loadUnaligned(fromByteOffset: 12, as: UInt32.self).littleEndian)
        }
        guard splatCount > 0 else {
            throw AbuXRSplatLoaderError.emptySplatCloud
        }

        let expectedBytes = 16 + splatCount * 14 * MemoryLayout<Float>.size
        guard data.count == expectedBytes else {
            throw AbuXRSplatLoaderError.corruptedBufferSize(expected: expectedBytes, actual: data.count)
        }

        var positions = [SIMD3<Float>](repeating: .zero, count: splatCount)
        var scales = [SIMD3<Float>](repeating: SIMD3<Float>(repeating: 0.005), count: splatCount)
        var rotationsWXYZ = [SIMD4<Float>](repeating: SIMD4<Float>(1, 0, 0, 0), count: splatCount)
        var opacities = [Float](repeating: 1.0, count: splatCount)
        var sh0 = [SIMD3<Float>](repeating: .zero, count: splatCount)

        let posByteOffset = 16
        let scaleByteOffset = posByteOffset + splatCount * 12
        let rotByteOffset = scaleByteOffset + splatCount * 12
        let opByteOffset = rotByteOffset + splatCount * 16
        let shByteOffset = opByteOffset + splatCount * 4

        data.withUnsafeBytes { raw in
            for i in 0..<splatCount {
                let pOff = posByteOffset + i * 12
                let px = sanitizeFinite(raw.loadUnaligned(fromByteOffset: pOff, as: Float.self))
                let py = sanitizeFinite(raw.loadUnaligned(fromByteOffset: pOff + 4, as: Float.self))
                let pz = sanitizeFinite(raw.loadUnaligned(fromByteOffset: pOff + 8, as: Float.self))
                positions[i] = SIMD3<Float>(px, py, pz)

                let sOff = scaleByteOffset + i * 12
                let sx = raw.loadUnaligned(fromByteOffset: sOff, as: Float.self)
                let sy = raw.loadUnaligned(fromByteOffset: sOff + 4, as: Float.self)
                let sz = raw.loadUnaligned(fromByteOffset: sOff + 8, as: Float.self)
                scales[i] = sanitizeScale(SIMD3<Float>(sx, sy, sz))

                let rOff = rotByteOffset + i * 16
                let rw = raw.loadUnaligned(fromByteOffset: rOff, as: Float.self)
                let rx = raw.loadUnaligned(fromByteOffset: rOff + 4, as: Float.self)
                let ry = raw.loadUnaligned(fromByteOffset: rOff + 8, as: Float.self)
                let rz = raw.loadUnaligned(fromByteOffset: rOff + 12, as: Float.self)
                rotationsWXYZ[i] = sanitizeQuaternionWXYZ(SIMD4<Float>(rw, rx, ry, rz))

                let oOff = opByteOffset + i * 4
                let op = sanitizeFinite(raw.loadUnaligned(fromByteOffset: oOff, as: Float.self), fallback: 0.5)
                opacities[i] = max(0, min(1.0, op))

                let hOff = shByteOffset + i * 12
                let h0 = sanitizeFinite(raw.loadUnaligned(fromByteOffset: hOff, as: Float.self))
                let h1 = sanitizeFinite(raw.loadUnaligned(fromByteOffset: hOff + 4, as: Float.self))
                let h2 = sanitizeFinite(raw.loadUnaligned(fromByteOffset: hOff + 8, as: Float.self))
                sh0[i] = SIMD3<Float>(h0, h1, h2)
            }
        }

        return AbuXRSplatBuffers(
            splatCount: splatCount,
            positions: positions,
            scales: scales,
            rotationsWXYZ: rotationsWXYZ,
            opacities: opacities,
            sphericalHarmonics0: sh0
        )
    }

    public static func extractSplatBufferFromUsdz(_ usdzData: Data) throws -> AbuXRSplatBuffers? {
        try usdzData.withUnsafeBytes { (bytes: UnsafeRawBufferPointer) in
            var offset = 0
            while bytes.count - offset >= 30 {
                let signature = bytes.loadUnaligned(fromByteOffset: offset, as: UInt32.self).littleEndian
                guard signature == 0x04034b50 else { break }
                func field16(_ relative: Int) -> Int {
                    Int(bytes.loadUnaligned(fromByteOffset: offset + relative, as: UInt16.self).littleEndian)
                }
                let flags = field16(6)
                let method = field16(8)
                let length = Int(bytes.loadUnaligned(fromByteOffset: offset + 18, as: UInt32.self).littleEndian)
                let nameStart = offset + 30
                let nameEnd = nameStart + field16(26)
                let payloadStart = nameEnd + field16(28)
                guard flags & 0x09 == 0, payloadStart <= bytes.count, length <= bytes.count - payloadStart else {
                    throw AbuXRSplatLoaderError.invalidArchive
                }
                let end = payloadStart + length
                if bytes[nameStart..<nameEnd].elementsEqual("splats_rkit5.bin".utf8) {
                    guard method == 0 else { throw AbuXRSplatLoaderError.invalidArchive }
                    return try decodeBinarySplatBuffer(Data(bytes[payloadStart..<end]))
                }
                offset = end
            }
            return nil
        }
    }

    /// Returns parsed 3DGS buffers if the USDZ contains an embedded `splats_rkit5.bin` buffer
    /// or OpenUSD `ParticleField3DGaussianSplat` prims; returns `nil` for standard polygon mesh USDZs.
    public static func loadSplatBuffersIfPresent(from url: URL) throws -> AbuXRSplatBuffers? {
        let data = try Data(contentsOf: url, options: .mappedIfSafe)
        if let embedded = try extractSplatBufferFromUsdz(data) {
            return embedded
        }
        #if canImport(USDKit)
        if #available(iOS 27.0, visionOS 27.0, macOS 27.0, *) {
            let stage = try USDStage.open(url)
            var allPositions: [SIMD3<Float>] = []
            var allScales: [SIMD3<Float>] = []
            var allRotationsWXYZ: [SIMD4<Float>] = []
            var allOpacities: [Float] = []
            var allSH0: [SIMD3<Float>] = []
            var foundSplatPrim = false

            for prim in stage.descendants where prim.isSchema("ParticleField3DGaussianSplat") {
                foundSplatPrim = true
                guard let positions = prim["positions", as: USDArray<USDValue.Vec3f>.self],
                      let scales = prim["scales", as: USDArray<USDValue.Vec3f>.self],
                      let rotations = prim["orientations", as: USDArray<USDValue.Quatf>.self],
                      let opacities = prim["opacities", as: USDArray<Float>.self],
                      let colors = prim["radiance:sphericalHarmonicsCoefficients", as: USDArray<USDValue.Vec3f>.self],
                      [scales.count, rotations.count, opacities.count].allSatisfy({ $0 == positions.count }),
                      colors.count >= positions.count
                else { throw AbuXRSplatLoaderError.invalidSplatAttributes }

                let shStep = max(1, colors.count / max(1, positions.count))
                for index in positions.indices {
                    let p = positions[index]
                    let s = scales[index]
                    let q = rotations[index]
                    let c = colors[index * shStep]
                    allPositions.append(SIMD3(sanitizeFinite(p.x), sanitizeFinite(p.y), sanitizeFinite(p.z)))
                    allScales.append(sanitizeScale(SIMD3(s.x, s.y, s.z)))
                    allRotationsWXYZ.append(sanitizeQuaternionWXYZ(SIMD4(q.real, q.imaginary.x, q.imaginary.y, q.imaginary.z)))
                    allOpacities.append(max(0, min(1, sanitizeFinite(opacities[index], fallback: 0.5))))
                    allSH0.append(SIMD3(sanitizeFinite(c.x), sanitizeFinite(c.y), sanitizeFinite(c.z)))
                }
            }

            guard foundSplatPrim else { return nil }
            guard !allPositions.isEmpty else { throw AbuXRSplatLoaderError.emptySplatCloud }
            return AbuXRSplatBuffers(
                splatCount: allPositions.count,
                positions: allPositions,
                scales: allScales,
                rotationsWXYZ: allRotationsWXYZ,
                opacities: allOpacities,
                sphericalHarmonics0: allSH0
            )
        }
        #endif
        return nil
    }

    public static var supportsNativeSplatRendering: Bool {
        #if canImport(USDKit) && !targetEnvironment(simulator) && !targetEnvironment(macCatalyst)
        if #available(iOS 27.0, visionOS 27.0, macOS 27.0, *) {
            return MTLCreateSystemDefaultDevice()?.supportsFamily(.apple7) == true
        }
        #endif
        return false
    }

    @MainActor
    public static func makeRealityKitSplatEntity(
        from buffers: AbuXRSplatBuffers,
        castsGroundingShadow: Bool = false
    ) throws -> Entity {
        #if canImport(USDKit) && !targetEnvironment(simulator) && !targetEnvironment(macCatalyst)
        if #available(iOS 27.0, visionOS 27.0, macOS 27.0, *), supportsNativeSplatRendering {
            let count = buffers.splatCount
            guard count > 0 else { throw AbuXRSplatLoaderError.emptySplatCloud }
            guard [
                buffers.positions.count,
                buffers.scales.count,
                buffers.rotationsWXYZ.count,
                buffers.opacities.count,
                buffers.sphericalHarmonics0.count,
            ].allSatisfy({ $0 == count }) else {
                throw AbuXRSplatLoaderError.invalidSplatAttributes
            }

            func upload<Element>(_ values: [Element], format: MTLAttributeFormat) throws -> GaussianSplatResource.BufferDescriptor {
                let stride = MemoryLayout<Element>.stride
                let capacity = (count * stride + 255) & ~255
                let buffer = try LowLevelBuffer(descriptor: .init(capacity: capacity, sizeMultiple: 16))
                buffer.withUnsafeMutableBytes { destination in
                    values.withUnsafeBytes { destination.copyMemory(from: $0) }
                }
                return .init(buffer: buffer, format: format, stride: stride, offset: 0)
            }

            let fields = try GaussianSplatResource.BufferResource(
                count: count,
                position: upload(buffers.positions, format: .float3),
                scale: upload(buffers.scales, format: .float3),
                rotation: upload(buffers.rotationsWXYZ, format: .float4),
                opacity: upload(buffers.opacities, format: .float),
                sphericalHarmonics: (upload(buffers.sphericalHarmonics0, format: .float3), .zero)
            )
            var resource = GaussianSplatResource(fields)
            resource.scaleActivation = .identity
            resource.opacityActivation = .identity
            if let srgb = CGColorSpace(name: CGColorSpace.sRGB) {
                resource.colorSpace = srgb
            }
            let entity = Entity()
            entity.name = "AbuXR_GaussianSplat"
            entity.components.set(GaussianSplatComponent(resource))
            if castsGroundingShadow {
                entity.components.set(GroundingShadowComponent(castsShadow: true))
            }
            return entity
        }
        #endif
        throw AbuXRSplatLoaderError.unsupportedDeviceGPU
    }
}
