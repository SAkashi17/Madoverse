// The words on the screen (Japanese).
import MadoversePhoneKit

enum Texts {
    static func linkState(_ state: LinkState, paired: Bool) -> String {
        switch state {
        case .unpaired: return "未ペアリング"
        case .connecting: return "接続しています…"
        case .connected: return "接続中"
        case .waiting: return "つなぎ直しています…"
        case .stopped(let reason): return stopReason(reason, paired: paired)
        }
    }

    static func stopReason(_ reason: StopReason, paired: Bool) -> String {
        switch reason {
        case .byUser: return paired ? "切断" : "未ペアリング"
        case .pairingRejected: return "ペアリングできませんでした"
        case .deviceUnknown: return "登録が取り消されました"
        case .certificateMismatch: return "相手のMacを確かめられません"
        case .protocolErrors: return "通信に問題があります"
        }
    }

    /// What to do next, for a stopped link.
    static func stopAdvice(_ reason: StopReason) -> String? {
        switch reason {
        case .byUser: return nil
        case .pairingRejected: return "コードの期限（5分）が切れたか、使用済みです。Macの画面の新しいQRコードを読んでください。"
        case .deviceUnknown: return "Macでこの端末の登録が取り消されました。もう一度QRコードを読んでください。"
        case .certificateMismatch: return "QRコードの指紋と、接続先の証明書が一致しません。Macの画面のQRコードを読み直してください。"
        case .protocolErrors: return "Macのアプリとこのアプリの版が合っていない可能性があります。"
        }
    }

    static func poseReason(_ reason: String) -> String {
        switch reason {
        case "": return "位置が決まっています"
        case "no_markers": return "印が見えません"
        case "too_few_inliers": return "使える印が足りません"
        case "residual": return "印の角が合いません"
        case "distance": return "距離が範囲の外です"
        case "ambiguous": return "向きが決まりません。印をもう1枚映してください"
        case "out_of_range": return "観察範囲の外です"
        default: return reason
        }
    }

    static func notice(_ notice: Notice) -> String {
        if let text = notice.text, !text.isEmpty { return text }
        switch notice.code {
        case "phone_lost", "show_markers": return "箱のまわりの印をスマートフォンで映してください"
        case "phone_stale": return "印を映し続けてください"
        case "out_of_range": return "観察範囲の外です。箱のまわりへ戻ってください"
        case "mode_ending": return "立体視モードを終わります"
        default: return notice.code
        }
    }
}
