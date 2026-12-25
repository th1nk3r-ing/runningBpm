import UIKit

enum HapticManager {

    private static let rigid = UIImpactFeedbackGenerator(style: .rigid)
    private static let light = UIImpactFeedbackGenerator(style: .light)
    private static let soft  = UIImpactFeedbackGenerator(style: .soft)

    /// 提前 prepare 以减少首次触觉延迟
    static func prepare() {
        rigid.prepare()
        light.prepare()
        soft.prepare()
    }

    /// 主要操作按钮点击反馈（BPM/启停/重置）
    static func tap() {
        rigid.impactOccurred()
    }

    /// 轻量操作反馈（音量倍率按钮）
    static func lightTap() {
        light.impactOccurred()
    }

    static func lockFeedback() {
        soft.impactOccurred()
    }
}
