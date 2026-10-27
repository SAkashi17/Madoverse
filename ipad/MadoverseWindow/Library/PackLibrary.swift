// The iPad's scenes: the window-mode packs copied into the app when it was built (ipad/Packs, scripts/bundle-packs.sh)
// and those the user puts into the app's Documents folder (Finder's iPad window, or the Files app; one folder per
// pack: <id>/<version>/manifest.json). Every pack is read; one the iPad cannot draw yet stays listed with the reason.
import Foundation
import MadoverseWindowKit

struct LibraryEntry: Identifiable, Hashable {
    var id: String { directory.path }
    var directory: URL
    var packId: String
    var title: String
    var bundled: Bool
    var problem: String?      // why it cannot be shown (unreadable, or not drawn on the iPad yet)
    var pack: WindowPack?     // as read (its place and picture for the globe)

    static func == (a: LibraryEntry, b: LibraryEntry) -> Bool { a.directory == b.directory }
    func hash(into h: inout Hasher) { h.combine(directory) }
}

enum PackLibrary {
    static var documents: URL { FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0] }
    static var bundled: URL? { Bundle.main.url(forResource: "Packs", withExtension: nil) }

    static func scan() -> [LibraryEntry] {
        var out: [LibraryEntry] = []
        var seen = Set<String>()
        // The user's packs first: a pack of the same id there replaces the bundled one.
        for (root, isBundled) in [(documents, false), (bundled, true)] {
            guard let root else { continue }
            for dir in findPackDirectories(in: root) {
                do {
                    let p = try WindowPack.load(directory: dir)
                    guard seen.insert(p.id).inserted else { continue }
                    out.append(LibraryEntry(directory: dir, packId: p.id, title: p.title, bundled: isBundled,
                                            problem: p.showable ? nil : p.unsupported.joined(separator: "、"), pack: p))
                } catch {
                    out.append(LibraryEntry(directory: dir, packId: dir.lastPathComponent, title: dir.deletingLastPathComponent().lastPathComponent,
                                            bundled: isBundled, problem: "\(error)"))
                }
            }
        }
        return out
    }
}
