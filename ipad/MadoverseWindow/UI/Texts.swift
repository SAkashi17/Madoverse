// The words on the screen (Japanese).
import MadoverseWindowKit

enum Texts {
    static let noPacks = "Macで作った窓モードの景色のフォルダ（例：door_rain）を、Finderでこのアプリの書類フォルダへ入れてから「景色を読み直す」を押してください。アプリを作るときに ipad/scripts/bundle-packs.sh で入れることもできます。"
    static let addPacks = "景色を足すには、MacのFinderでiPadを選び「ファイル」からこのアプリへ、パックのフォルダ（<id>/<版>/manifest.json）を入れます。iPadの「ファイル」アプリからも入れられます。"
    static let viewpointFooter = "奥行きの扱いの「自動」は、パックの指定か、窓から見えるいちばん近いものの距離で決めます（1.5 m以上は固定、0.5 m以上はなめらか、それより近いと追従）。水平に保つと、iPadを傾けても地平線が傾きません（45°まで）。"
    static let axesFooter = "前面カメラの向きは、顔の上下とiPadの重力の向きを数十回くらべて自動で確かめます。顔をまっすぐにして、iPadを立てて見ていれば決まります。"

    static func depth(_ d: DepthSetting) -> String {
        switch d {
        case .auto: return "自動"
        case .fixed: return "固定（普段の距離）"
        case .smoothed: return "なめらか（半分だけ追う）"
        case .tracked: return "追従"
        }
    }

    static func zMode(_ m: ZAxisMode) -> String {
        switch m {
        case .fixed: return "固定"
        case .smoothed: return "なめらか"
        case .tracked: return "追従"
        }
    }

    static func eyeState(_ s: EyeState) -> String {
        switch s {
        case .none: return "まだ測っていません（普段の位置）"
        case .tracking: return "追っています"
        case .holding: return "見失いました（その場で保持）"
        case .returning: return "見失いました（普段の位置へ戻しています）"
        }
    }

    static func axes(_ t: FaceTracker.Snapshot) -> String {
        let which = t.axesDocumented ? "説明書どおり" : "説明書と違う向きに補正"
        switch t.axesState {
        case "確定": return "確定（\(which)）"
        case "確認中": return "確認中（\(t.axesVotes)回、いまは\(which)）"
        default: return "未確認（説明書どおりで描いています）"
        }
    }
}
