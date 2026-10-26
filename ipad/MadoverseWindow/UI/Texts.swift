// The words on the screen (Japanese).
import Foundation
import MadoverseWindowKit

enum Texts {
    static let noPacks = "画面をタップして「写真を追加」から写真を景色にできます。Macで作った窓モードの景色のフォルダ（例：door_rain）を、Finderでこのアプリの書類フォルダへ入れてから「景色を読み直す」を押すこともできます。"
    static let addPacks = "写真は、画面をタップして「写真を追加」から遠くの景色にできます。Macで作った景色を足すには、MacのFinderでiPadを選び「ファイル」からこのアプリへ、パックのフォルダ（<id>/<版>/manifest.json）を入れます。iPadの「ファイル」アプリからも入れられます。足した景色は、一覧で長押しすると削除できます。"
    static let viewpointFooter = "奥行きの扱いの「自動」は、パックの指定か、窓から見えるいちばん近いものの距離で決めます（1.5 m以上は固定、0.5 m以上はなめらか、それより近いと追従）。水平に保つと、iPadを傾けても地平線が傾きません（45°まで）。"
    static let axesFooter = "前面カメラの向きは、顔の上下とiPadの重力の向きを数十回くらべて自動で確かめます。顔をまっすぐにして、iPadを立てて見ていれば決まります。"

    static func photoTitle(_ date: Date) -> String {
        let f = DateFormatter()
        f.locale = Locale(identifier: "ja_JP")
        f.dateFormat = "写真 M月d日 H:mm"
        return f.string(from: date)
    }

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
