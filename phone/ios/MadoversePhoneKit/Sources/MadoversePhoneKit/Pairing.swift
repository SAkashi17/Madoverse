// Pairing (SPEC 13.6): the QR code on the three screens carries the Window's address, the SHA-256 of its self-signed
// certificate and a one-time pairing code. The device token the Window returns is kept in the keychain.
import Foundation
import Security

/// The content of the pairing QR code: one line of JSON,
/// {"madoverse":"phone-pairing","v":1,"host":…,"port":…,"cert_sha256":…,"code":…,"expires_unix":…,"name":…}.
public struct PairingInfo: Equatable, Sendable {
    public var host: String
    public var port: UInt16
    /// SHA-256 of the DER of the Window's leaf certificate, lowercase hex (64 characters).
    public var certSHA256: String
    /// One-time pairing code, lowercase hex (32 characters, 128 bits).
    public var code: String
    public var expiresUnix: Int64?
    public var name: String?

    public enum ParseError: Error, Equatable {
        case notPairingCode
        case badField(String)
    }

    public static func parse(_ text: String) throws -> PairingInfo {
        guard text.utf8.count <= 512, let data = text.data(using: .utf8),
              let object = try? JSONSerialization.jsonObject(with: data), let o = object as? [String: Any],
              o["madoverse"] as? String == "phone-pairing" else { throw ParseError.notPairingCode }
        guard let v = o["v"] as? NSNumber, CFGetTypeID(v) != CFBooleanGetTypeID(), v.intValue == 1 else {
            throw ParseError.badField("v")
        }
        guard let host = o["host"] as? String, isPlausibleHost(host) else { throw ParseError.badField("host") }
        guard let p = o["port"] as? NSNumber, CFGetTypeID(p) != CFBooleanGetTypeID(),
              p.doubleValue == p.doubleValue.rounded(), (1...65535).contains(p.intValue) else {
            throw ParseError.badField("port")
        }
        guard let fingerprint = o["cert_sha256"] as? String, Hex.isLowercaseHex(fingerprint, length: 64) else {
            throw ParseError.badField("cert_sha256")
        }
        guard let code = o["code"] as? String, Hex.isLowercaseHex(code, length: 32) else { throw ParseError.badField("code") }
        var expires: Int64?
        if let e = o["expires_unix"] {
            guard let n = e as? NSNumber, CFGetTypeID(n) != CFBooleanGetTypeID() else { throw ParseError.badField("expires_unix") }
            expires = n.int64Value
        }
        var name: String?
        if let n = o["name"] {
            guard let s = n as? String else { throw ParseError.badField("name") }
            name = String(s.prefix(64))
        }
        return PairingInfo(host: host, port: UInt16(p.intValue), certSHA256: fingerprint, code: code,
                           expiresUnix: expires, name: name)
    }

    public init(host: String, port: UInt16, certSHA256: String, code: String, expiresUnix: Int64? = nil, name: String? = nil) {
        self.host = host
        self.port = port
        self.certSHA256 = certSHA256
        self.code = code
        self.expiresUnix = expiresUnix
        self.name = name
    }

    /// A host name or an IPv4/IPv6 literal; nothing that could change the URL's meaning.
    static func isPlausibleHost(_ host: String) -> Bool {
        guard !host.isEmpty, host.utf8.count <= 253 else { return false }
        let allowed = Set("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-:%")
        return host.allSatisfy { allowed.contains($0) }
    }
}

/// What the phone keeps after pairing. The whole record is stored as one keychain item (the token is the secret).
public struct PairingRecord: Codable, Equatable, Sendable {
    public var host: String
    public var port: UInt16
    public var certSHA256: String
    public var deviceToken: String
    public var windowName: String?
    public var pairedAtUnix: Int64

    public init(host: String, port: UInt16, certSHA256: String, deviceToken: String, windowName: String?, pairedAtUnix: Int64) {
        self.host = host
        self.port = port
        self.certSHA256 = certSHA256
        self.deviceToken = deviceToken
        self.windowName = windowName
        self.pairedAtUnix = pairedAtUnix
    }
}

public protocol PairingStore: AnyObject, Sendable {
    func load() -> PairingRecord?
    func save(_ record: PairingRecord) throws
    func clear()
}

/// For tests and previews: nothing leaves the process.
public final class MemoryPairingStore: PairingStore, @unchecked Sendable {
    private let lock = NSLock()
    private var record: PairingRecord?

    public init(_ record: PairingRecord? = nil) { self.record = record }

    public func load() -> PairingRecord? { lock.withLock { record } }
    public func save(_ record: PairingRecord) throws { lock.withLock { self.record = record } }
    public func clear() { lock.withLock { record = nil } }
}

/// The app's store: one generic-password item, this device only, available after the first unlock, never synchronised.
public final class KeychainPairingStore: PairingStore, @unchecked Sendable {
    private let service: String
    private let account = "window"

    public enum StoreError: Error { case keychain(OSStatus) }

    public init(service: String = "local.madoverse.phone.pairing") { self.service = service }

    private var baseQuery: [String: Any] {
        [kSecClass as String: kSecClassGenericPassword,
         kSecAttrService as String: service,
         kSecAttrAccount as String: account,
         kSecAttrSynchronizable as String: false,
         kSecUseDataProtectionKeychain as String: true]
    }

    public func load() -> PairingRecord? {
        var query = baseQuery
        query[kSecReturnData as String] = true
        query[kSecMatchLimit as String] = kSecMatchLimitOne
        var result: CFTypeRef?
        guard SecItemCopyMatching(query as CFDictionary, &result) == errSecSuccess, let data = result as? Data else { return nil }
        return try? JSONDecoder().decode(PairingRecord.self, from: data)
    }

    public func save(_ record: PairingRecord) throws {
        let data = try JSONEncoder().encode(record)
        SecItemDelete(baseQuery as CFDictionary)
        var query = baseQuery
        query[kSecValueData as String] = data
        query[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        let status = SecItemAdd(query as CFDictionary, nil)
        guard status == errSecSuccess else { throw StoreError.keychain(status) }
    }

    public func clear() { SecItemDelete(baseQuery as CFDictionary) }
}
