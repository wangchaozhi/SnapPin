#include "i18n.h"

#include <QCoreApplication>
#include <QHash>
#include <QLocale>
#include <QPointer>
#include <QTranslator>

namespace {

enum class UiLang { Zh, En, Ja };

UiLang resolveLanguage(const QString& pref)
{
    auto parseTag = [](const QString& raw, UiLang& out) -> bool {
        const QString s = raw.trimmed().toLower();
        if (s.startsWith(QLatin1String("zh"))) {
            out = UiLang::Zh;
            return true;
        }
        if (s.startsWith(QLatin1String("ja"))) {
            out = UiLang::Ja;
            return true;
        }
        if (s.startsWith(QLatin1String("en"))) {
            out = UiLang::En;
            return true;
        }
        return false;
    };

    UiLang lang = UiLang::Zh;
    if (parseTag(qEnvironmentVariable("SNAPPIN_LANG"), lang))
        return lang;
    if (!pref.isEmpty() && pref != QLatin1String("auto") && parseTag(pref, lang))
        return lang;

    // 跟随系统首选显示语言（uiLanguages）
    const QStringList uiLangs = QLocale::system().uiLanguages();
    if (!uiLangs.isEmpty()) {
        const QString primary = uiLangs.first().trimmed().toLower();
        if (primary.startsWith(QLatin1String("zh")))
            return UiLang::Zh;
        if (primary.startsWith(QLatin1String("ja")))
            return UiLang::Ja;
        return UiLang::En;
    }
    const QLocale::Language sys = QLocale::system().language();
    if (sys == QLocale::Chinese)
        return UiLang::Zh;
    if (sys == QLocale::Japanese)
        return UiLang::Ja;
    return UiLang::En;
}

class DictTranslator final : public QTranslator {
public:
    DictTranslator(const QHash<QByteArray, QString>* dict, QObject* parent)
        : QTranslator(parent)
        , m_dict(dict)
    {
    }

    QString translate(const char* /*context*/, const char* sourceText, const char* /*disambiguation*/,
                      int /*n*/) const override
    {
        if (!sourceText || !m_dict)
            return {};
        return m_dict->value(QByteArray(sourceText));
    }

    bool isEmpty() const override { return false; }

private:
    const QHash<QByteArray, QString>* m_dict = nullptr;
};

const QHash<QByteArray, QString>& englishDict()
{
    static const QHash<QByteArray, QString> kDict = {
        // 托盘与主动作
        {"截图", QStringLiteral("Capture")},
        {"录屏", QStringLiteral("Record")},
        {"截图识字", QStringLiteral("OCR")},
        {"截图翻译", QStringLiteral("Translate")},
        {"贴图", QStringLiteral("Pin")},
        {"更多工具", QStringLiteral("Tools")},
        {"贴图管理", QStringLiteral("Pins")},
        {"隐藏 / 显示全部", QStringLiteral("Show / Hide All")},
        {"关闭全部", QStringLiteral("Close All")},
        {"恢复关闭的贴图", QStringLiteral("Restore Closed")},
        {"切换鼠标穿透", QStringLiteral("Click-Through")},
        {"截图历史", QStringLiteral("History")},
        {"开机自启", QStringLiteral("Launch at Login")},
        {"设置...", QStringLiteral("Settings...")},
        {"检查更新", QStringLiteral("Check Updates")},
        {"立即检查更新", QStringLiteral("Check Now")},
        {"退出", QStringLiteral("Quit")},

        // 工具栏与标注工具
        {"矩形（Shift：正方形）", QStringLiteral("Rectangle (Shift: Square)")},
        {"椭圆（Shift：圆）", QStringLiteral("Ellipse (Shift: Circle)")},
        {"直线（Shift：45° 吸附）", QStringLiteral("Line (Shift: Snap 45°)")},
        {"箭头（Shift：45° 吸附）", QStringLiteral("Arrow (Shift: Snap 45°)")},
        {"画笔", QStringLiteral("Pen")},
        {"荧光笔", QStringLiteral("Highlighter")},
        {"马赛克（勾选填充可切换高斯模糊）", QStringLiteral("Mosaic (enable Fill for Gaussian Blur)")},
        {"聚光灯：压暗周围，高亮突出重点区域", QStringLiteral("Spotlight: dim surroundings & highlight focus area")},
        {"橡皮擦：擦掉标注，露出原图", QStringLiteral("Eraser: erase annotations")},
        {"文字", QStringLiteral("Text")},
        {"序号（拖动可拉出指示尾巴）", QStringLiteral("Step Number (drag to add callout tail)")},
        {"颜色", QStringLiteral("Color")},
        {"选择颜色", QStringLiteral("Pick Color")},
        {"填充：实心图形 / 文字底色 / 马赛克高斯模糊",
         QStringLiteral("Fill: solid shapes / text background / Gaussian blur mosaic")},
        {"美化：导出时自动添加圆角、阴影与渐变背景 (Ctrl+B)",
         QStringLiteral("Beautify: rounded corners, shadow & gradient background (Ctrl+B)")},
        {"撤销 (Ctrl+Z)", QStringLiteral("Undo (Ctrl+Z)")},
        {"重做 (Ctrl+Y)", QStringLiteral("Redo (Ctrl+Y)")},
        {"长截图：滚动选区内容自动拼接 (Ctrl+L)", QStringLiteral("Scrolling Capture (Ctrl+L)")},
        {"录屏：录制选区生成 MP4 视频或 GIF 动图 (Ctrl+G)", QStringLiteral("Record Region to MP4 / GIF (Ctrl+G)")},
        {"识别文字 (Ctrl+R)", QStringLiteral("Recognize Text / OCR (Ctrl+R)")},
        {"翻译：识别文字并把译文贴在原处 (Ctrl+E)", QStringLiteral("Translate Overlay (Ctrl+E)")},
        {"贴图 (Ctrl+T)", QStringLiteral("Pin to Screen (Ctrl+T)")},
        {"保存 (Ctrl+S)", QStringLiteral("Save (Ctrl+S)")},
        {"复制到剪贴板 (Ctrl+C / 双击 / 回车)，Esc 取消",
         QStringLiteral("Copy to Clipboard (Ctrl+C / Double-Click / Enter), Esc to cancel")},
        {"Shift 切换格式 · C 复制", QStringLiteral("Shift: Format · C: Copy")},

        // 录屏控制条
        {"录屏", QStringLiteral("Screen Recording")},
        {"● 开始录制", QStringLiteral("● Record")},
        {"暂停", QStringLiteral("Pause")},
        {"继续", QStringLiteral("Resume")},
        {"■ 完成", QStringLiteral("■ Stop")},
        {"取消 (Esc)", QStringLiteral("Cancel (Esc)")},
        {"放弃录制 (Esc)", QStringLiteral("Discard (Esc)")},
        {"高清", QStringLiteral("High")},
        {"标准", QStringLiteral("Standard")},
        {"小体积", QStringLiteral("Compact")},
        {"鼠标 开", QStringLiteral("Cursor On")},
        {"鼠标 关", QStringLiteral("Cursor Off")},
        {"3s 倒计时", QStringLiteral("3s Timer")},
        {"无倒计时", QStringLiteral("No Timer")},
        {"正在生成文件…", QStringLiteral("Exporting…")},
        {"正在保存 MP4 视频…", QStringLiteral("Saving MP4 video…")},
        {"正在生成 GIF 动图…", QStringLiteral("Encoding GIF…")},
        {"已保存并复制", QStringLiteral("Saved & Copied")},
        {"✓ 已保存并复制 (%1)", QStringLiteral("✓ Saved & Copied (%1)")},
        {"打开", QStringLiteral("Open")},
        {"显示文件", QStringLiteral("Reveal")},
        {"另存为", QStringLiteral("Save As")},
        {"导出失败", QStringLiteral("Export failed")},
        {"导出失败：%1", QStringLiteral("Export failed: %1")},
        {"点击切换帧率", QStringLiteral("Click to switch FPS")},
        {"开启或关闭录制鼠标指针", QStringLiteral("Toggle mouse cursor in recording")},
        {"开启或关闭 3 秒录制倒计时", QStringLiteral("Toggle 3-second countdown")},

        // 长截图
        {"长截图", QStringLiteral("Scrolling Capture")},
        {"在选区内上下滚动，自动拼接", QStringLiteral("Scroll inside region to stitch")},
        {"复制完成", QStringLiteral("Copy & Finish")},
        {"贴图", QStringLiteral("Pin")},
        {"保存", QStringLiteral("Save")},
        {"取消", QStringLiteral("Cancel")},
        {"未能接上，请往回滚一点", QStringLiteral("Alignment lost — scroll back slightly")},
        {"已达到最大高度", QStringLiteral("Maximum height reached")},
        {"去授权", QStringLiteral("Grant Permission")},
        {"选区跨越多块屏幕，已自动贴合当前主选区所在屏幕",
         QStringLiteral("Selection spans multiple displays; snapped to primary display of region")},

        // 贴图右键菜单
        {"复制\tCtrl+C", QStringLiteral("Copy\tCtrl+C")},
        {"另存为...\tCtrl+S", QStringLiteral("Save As...\tCtrl+S")},
        {"原始大小\t0", QStringLiteral("Original Size\t0")},
        {"旋转 / 翻转", QStringLiteral("Rotate / Flip")},
        {"向左旋转\t1", QStringLiteral("Rotate Left\t1")},
        {"向右旋转\t2", QStringLiteral("Rotate Right\t2")},
        {"水平翻转\t3", QStringLiteral("Flip Horizontal\t3")},
        {"垂直翻转\t4", QStringLiteral("Flip Vertical\t4")},
        {"关闭\tEsc", QStringLiteral("Close\tEsc")},
        {"关闭", QStringLiteral("Close")},
        {"关闭（Esc）", QStringLiteral("Close (Esc)")},
        {"不透明度 %1%", QStringLiteral("Opacity %1%")},

        // OCR 与翻译窗口
        {"复制", QStringLiteral("Copy")},
        {"复制全部", QStringLiteral("Copy All")},
        {"复制译文", QStringLiteral("Copy Translation")},
        {"已复制", QStringLiteral("Copied")},
        {"原文", QStringLiteral("Original")},
        {"显示原文", QStringLiteral("Show Original")},
        {"显示译文", QStringLiteral("Show Translation")},
        {"查找", QStringLiteral("Find")},
        {"替换", QStringLiteral("Replace")},
        {"替换为", QStringLiteral("Replace with")},
        {"全部替换", QStringLiteral("Replace All")},
        {"区分大小写", QStringLiteral("Case Sensitive")},
        {"无结果", QStringLiteral("No matches")},
        {"正在识别文字…", QStringLiteral("Recognizing text…")},
        {"正在翻译…", QStringLiteral("Translating…")},
        {"没有识别到文字", QStringLiteral("No text recognized")},
        {"文字识别失败：%1", QStringLiteral("OCR failed: %1")},

        // 截图历史与设置
        {"截图历史 - SnapPin", QStringLiteral("Capture History - SnapPin")},
        {"打开历史文件夹", QStringLiteral("Open History Folder")},
        {"打开文件夹", QStringLiteral("Open Folder")},
        {"清空历史", QStringLiteral("Clear History")},
        {"删除", QStringLiteral("Delete")},
        {"删除全部截图历史？", QStringLiteral("Delete all capture history?")},
        {"常规", QStringLiteral("General")},
        {"快捷键", QStringLiteral("Shortcuts")},
        {"外观", QStringLiteral("Appearance")},
        {"语言：", QStringLiteral("Language:")},
        {"跟随系统", QStringLiteral("Follow System")},
        {"启动", QStringLiteral("Startup")},
        {"开机时自动启动", QStringLiteral("Launch at login")},
        {"自动检查更新（当前版本 %1）", QStringLiteral("Automatically check for updates (current %1)")},
        {"截图时包含鼠标指针", QStringLiteral("Include mouse cursor in screenshots")},
        {"截屏方式：", QStringLiteral("Capture backend:")},
        {"图标配色：", QStringLiteral("Icon palette:")},
        {"保存每次截图到历史", QStringLiteral("Save every capture to history")},
        {"最多保留：", QStringLiteral("Keep at most:")},
        {" 张", QStringLiteral(" items")},
        {"文件名：", QStringLiteral("Filename:")},
        {"默认格式：", QStringLiteral("Default format:")},
        {"JPG 质量：", QStringLiteral("JPG quality:")},
        {"快速保存到：", QStringLiteral("Quick-save to:")},
        {"快速保存目录", QStringLiteral("Quick-save Directory")},
        {"浏览…", QStringLiteral("Browse…")},
        {"清空", QStringLiteral("Clear")},
        {"刷新", QStringLiteral("Refresh")},
        {"服务：", QStringLiteral("Provider:")},
        {"接口地址：", QStringLiteral("Endpoint URL:")},
        {"模型：", QStringLiteral("Model:")},
        {"API Key：", QStringLiteral("API Key:")},

        // 自动更新
        {"检查更新", QStringLiteral("Check for Updates")},
        {"发现新版本", QStringLiteral("Update Available")},
        {"立即更新", QStringLiteral("Update Now")},
        {"稍后", QStringLiteral("Later")},
        {"打开发布页", QStringLiteral("Open Release Page")},
        {"当前已是最新版本（%1）", QStringLiteral("You are up to date (%1)")},
        {"当前版本 %1", QStringLiteral("Current version %1")},
        {"正在下载 SnapPin %1", QStringLiteral("Downloading SnapPin %1")},
        {"正在连接服务器…", QStringLiteral("Connecting…")},
        {"检查更新失败", QStringLiteral("Update check failed")},
        {"更新失败", QStringLiteral("Update failed")},
        {"SnapPin 已更新", QStringLiteral("SnapPin Updated")},
        {"SnapPin 更新", QStringLiteral("SnapPin Update")},
        {"保存失败", QStringLiteral("Save Failed")},
        {"另存为...", QStringLiteral("Save As...")},
    };
    return kDict;
}

const QHash<QByteArray, QString>& japaneseDict()
{
    static const QHash<QByteArray, QString> kDict = {
        // トレイ・メインアクション
        {"截图", QStringLiteral("キャプチャ")},
        {"录屏", QStringLiteral("画面録画")},
        {"截图识字", QStringLiteral("OCR")},
        {"截图翻译", QStringLiteral("翻訳")},
        {"贴图", QStringLiteral("ピン留め")},
        {"更多工具", QStringLiteral("ツール")},
        {"贴图管理", QStringLiteral("ピン管理")},
        {"隐藏 / 显示全部", QStringLiteral("すべて表示 / 非表示")},
        {"关闭全部", QStringLiteral("すべて閉じる")},
        {"恢复关闭的贴图", QStringLiteral("閉じたピンを復元")},
        {"切换鼠标穿透", QStringLiteral("クリックスルー")},
        {"截图历史", QStringLiteral("履歴")},
        {"开机自启", QStringLiteral("ログイン時に起動")},
        {"设置...", QStringLiteral("設定...")},
        {"检查更新", QStringLiteral("アップデート確認")},
        {"立即检查更新", QStringLiteral("今すぐ確認")},
        {"退出", QStringLiteral("終了")},

        // ツールバー・注釈ツール
        {"矩形（Shift：正方形）", QStringLiteral("四角形 (Shift: 正方形)")},
        {"椭圆（Shift：圆）", QStringLiteral("楕円 (Shift: 正円)")},
        {"直线（Shift：45° 吸附）", QStringLiteral("直線 (Shift: 45° スナップ)")},
        {"箭头（Shift：45° 吸附）", QStringLiteral("矢印 (Shift: 45° スナップ)")},
        {"画笔", QStringLiteral("ペン")},
        {"荧光笔", QStringLiteral("マーカー")},
        {"马赛克（勾选填充可切换高斯模糊）", QStringLiteral("モザイク（塗りつぶしONでガウスぼかし）")},
        {"聚光灯：压暗周围，高亮突出重点区域", QStringLiteral("スポットライト：周囲を暗くして注目領域を強調")},
        {"橡皮擦：擦掉标注，露出原图", QStringLiteral("消しゴム：注釈を消去")},
        {"文字", QStringLiteral("テキスト")},
        {"序号（拖动可拉出指示尾巴）", QStringLiteral("番号スタンプ（ドラッグで引き出し線を追加）")},
        {"颜色", QStringLiteral("色")},
        {"选择颜色", QStringLiteral("色を選択")},
        {"填充：实心图形 / 文字底色 / 马赛克高斯模糊",
         QStringLiteral("塗りつぶし：図形塗りつぶし / 文字背景 / ガウスぼかし")},
        {"美化：导出时自动添加圆角、阴影与渐变背景 (Ctrl+B)",
         QStringLiteral("ビューティファイ：角丸・影・グラデーション背景を追加 (Ctrl+B)")},
        {"撤销 (Ctrl+Z)", QStringLiteral("元に戻す (Ctrl+Z)")},
        {"重做 (Ctrl+Y)", QStringLiteral("やり直す (Ctrl+Y)")},
        {"长截图：滚动选区内容自动拼接 (Ctrl+L)", QStringLiteral("スクロールキャプチャ (Ctrl+L)")},
        {"录屏：录制选区生成 MP4 视频或 GIF 动图 (Ctrl+G)", QStringLiteral("選択範囲を MP4 / GIF で録画 (Ctrl+G)")},
        {"识别文字 (Ctrl+R)", QStringLiteral("テキスト認識 / OCR (Ctrl+R)")},
        {"翻译：识别文字并把译文贴在原处 (Ctrl+E)", QStringLiteral("翻訳オーバーレイ (Ctrl+E)")},
        {"贴图 (Ctrl+T)", QStringLiteral("画面にピン留め (Ctrl+T)")},
        {"保存 (Ctrl+S)", QStringLiteral("保存 (Ctrl+S)")},
        {"复制到剪贴板 (Ctrl+C / 双击 / 回车)，Esc 取消",
         QStringLiteral("クリップボードにコピー (Ctrl+C / ダブルクリック / Enter)、Esc でキャンセル")},
        {"Shift 切换格式 · C 复制", QStringLiteral("Shift: 形式切替 · C: コピー")},

        // 録画コントロールバー
        {"录屏", QStringLiteral("画面録画")},
        {"● 开始录制", QStringLiteral("● 録画開始")},
        {"暂停", QStringLiteral("一時停止")},
        {"继续", QStringLiteral("再開")},
        {"■ 完成", QStringLiteral("■ 停止")},
        {"取消 (Esc)", QStringLiteral("キャンセル (Esc)")},
        {"放弃录制 (Esc)", QStringLiteral("録画を破棄 (Esc)")},
        {"高清", QStringLiteral("高画質")},
        {"标准", QStringLiteral("標準")},
        {"小体积", QStringLiteral("軽量")},
        {"鼠标 开", QStringLiteral("カーソル ON")},
        {"鼠标 关", QStringLiteral("カーソル OFF")},
        {"3s 倒计时", QStringLiteral("3秒タイマー")},
        {"无倒计时", QStringLiteral("タイマーなし")},
        {"正在生成文件…", QStringLiteral("書き出し中…")},
        {"正在保存 MP4 视频…", QStringLiteral("MP4 を保存中…")},
        {"正在生成 GIF 动图…", QStringLiteral("GIF を生成中…")},
        {"已保存并复制", QStringLiteral("保存してコピーしました")},
        {"✓ 已保存并复制 (%1)", QStringLiteral("✓ 保存＆コピー完了 (%1)")},
        {"打开", QStringLiteral("開く")},
        {"显示文件", QStringLiteral("場所を表示")},
        {"另存为", QStringLiteral("別名で保存")},
        {"导出失败", QStringLiteral("書き出しに失敗しました")},
        {"导出失败：%1", QStringLiteral("書き出し失敗：%1")},
        {"点击切换帧率", QStringLiteral("クリックでフレームレートを切替")},
        {"开启或关闭录制鼠标指针", QStringLiteral("マウスカーソル録画の ON/OFF")},
        {"开启或关闭 3 秒录制倒计时", QStringLiteral("3秒カウントダウンの ON/OFF")},

        // スクロールキャプチャ
        {"长截图", QStringLiteral("スクロールキャプチャ")},
        {"在选区内上下滚动，自动拼接", QStringLiteral("選択範囲内でスクロールして自動結合")},
        {"复制完成", QStringLiteral("コピーして完了")},
        {"贴图", QStringLiteral("ピン留め")},
        {"保存", QStringLiteral("保存")},
        {"取消", QStringLiteral("キャンセル")},
        {"未能接上，请往回滚一点", QStringLiteral("位置合わせに失敗しました。少し戻してください")},
        {"已达到最大高度", QStringLiteral("最大高さに達しました")},
        {"去授权", QStringLiteral("権限を許可")},
        {"选区跨越多块屏幕，已自动贴合当前主选区所在屏幕",
         QStringLiteral("複数ディスプレイにまたがるため、メイン選択画面に合わせて調整しました")},

        // ピン右クリックメニュー
        {"复制\tCtrl+C", QStringLiteral("コピー\tCtrl+C")},
        {"另存为...\tCtrl+S", QStringLiteral("別名で保存...\tCtrl+S")},
        {"原始大小\t0", QStringLiteral("元のサイズ\t0")},
        {"旋转 / 翻转", QStringLiteral("回転 / 反転")},
        {"向左旋转\t1", QStringLiteral("左に回転\t1")},
        {"向右旋转\t2", QStringLiteral("右に回転\t2")},
        {"水平翻转\t3", QStringLiteral("左右反転\t3")},
        {"垂直翻转\t4", QStringLiteral("上下反転\t4")},
        {"关闭\tEsc", QStringLiteral("閉じる\tEsc")},
        {"关闭", QStringLiteral("閉じる")},
        {"关闭（Esc）", QStringLiteral("閉じる (Esc)")},
        {"不透明度 %1%", QStringLiteral("不透明度 %1%")},

        // OCR・翻訳
        {"复制", QStringLiteral("コピー")},
        {"复制全部", QStringLiteral("すべてコピー")},
        {"复制译文", QStringLiteral("訳文をコピー")},
        {"已复制", QStringLiteral("コピーしました")},
        {"原文", QStringLiteral("原文")},
        {"显示原文", QStringLiteral("原文を表示")},
        {"显示译文", QStringLiteral("訳文を表示")},
        {"查找", QStringLiteral("検索")},
        {"替换", QStringLiteral("置換")},
        {"替换为", QStringLiteral("置換後の文字列")},
        {"全部替换", QStringLiteral("すべて置換")},
        {"区分大小写", QStringLiteral("大文字/小文字を区別")},
        {"无结果", QStringLiteral("一致なし")},
        {"正在识别文字…", QStringLiteral("文字認識中…")},
        {"正在翻译…", QStringLiteral("翻訳中…")},
        {"没有识别到文字", QStringLiteral("テキストが認識されませんでした")},
        {"文字识别失败：%1", QStringLiteral("OCR 失敗：%1")},

        // 履歴・設定
        {"截图历史 - SnapPin", QStringLiteral("キャプチャ履歴 - SnapPin")},
        {"打开历史文件夹", QStringLiteral("履歴フォルダを開く")},
        {"打开文件夹", QStringLiteral("フォルダを開く")},
        {"清空历史", QStringLiteral("履歴を消去")},
        {"删除", QStringLiteral("削除")},
        {"删除全部截图历史？", QStringLiteral("すべてのキャプチャ履歴を削除しますか？")},
        {"常规", QStringLiteral("一般")},
        {"快捷键", QStringLiteral("ショートカット")},
        {"外观", QStringLiteral("外観")},
        {"语言：", QStringLiteral("言語：")},
        {"跟随系统", QStringLiteral("システムに従う")},
        {"启动", QStringLiteral("起動")},
        {"开机时自动启动", QStringLiteral("ログイン時に自動起動")},
        {"自动检查更新（当前版本 %1）", QStringLiteral("アップデートを自動確認（現在 %1）")},
        {"截图时包含鼠标指针", QStringLiteral("スクリーンショットにカーソルを含める")},
        {"截屏方式：", QStringLiteral("キャプチャ方式：")},
        {"图标配色：", QStringLiteral("アイコン配色：")},
        {"保存每次截图到历史", QStringLiteral("すべてのキャプチャを履歴に保存")},
        {"最多保留：", QStringLiteral("最大保存数：")},
        {" 张", QStringLiteral(" 件")},
        {"文件名：", QStringLiteral("ファイル名：")},
        {"默认格式：", QStringLiteral("既定の形式：")},
        {"JPG 质量：", QStringLiteral("JPG 品質：")},
        {"快速保存到：", QStringLiteral("クイック保存先：")},
        {"快速保存目录", QStringLiteral("クイック保存フォルダ")},
        {"浏览…", QStringLiteral("参照…")},
        {"清空", QStringLiteral("クリア")},
        {"刷新", QStringLiteral("更新")},
        {"服务：", QStringLiteral("プロバイダー：")},
        {"接口地址：", QStringLiteral("エンドポイント URL：")},
        {"模型：", QStringLiteral("モデル：")},
        {"API Key：", QStringLiteral("API キー：")},

        // アップデート
        {"检查更新", QStringLiteral("アップデート確認")},
        {"立即检查更新", QStringLiteral("今すぐ確認")},
        {"发现新版本", QStringLiteral("新しいバージョンが利用可能です")},
        {"立即更新", QStringLiteral("今すぐ更新")},
        {"稍后", QStringLiteral("後で")},
        {"打开发布页", QStringLiteral("リリースページを開く")},
        {"当前已是最新版本（%1）", QStringLiteral("最新バージョンです（%1）")},
        {"当前版本 %1", QStringLiteral("現在のバージョン %1")},
        {"正在下载 SnapPin %1", QStringLiteral("SnapPin %1 をダウンロード中")},
        {"正在连接服务器…", QStringLiteral("サーバーに接続中…")},
        {"检查更新失败", QStringLiteral("アップデート確認に失敗しました")},
        {"更新失败", QStringLiteral("アップデートに失敗しました")},
        {"SnapPin 已更新", QStringLiteral("SnapPin を更新しました")},
        {"SnapPin 更新", QStringLiteral("SnapPin アップデート")},
        {"保存失败", QStringLiteral("保存失敗")},
        {"另存为...", QStringLiteral("別名で保存...")},
    };
    return kDict;
}

QPointer<QTranslator> g_activeTranslator;

} // namespace

void installAppTranslator(QCoreApplication& app, const QString& languagePref)
{
    if (g_activeTranslator) {
        app.removeTranslator(g_activeTranslator);
        delete g_activeTranslator;
        g_activeTranslator = nullptr;
    }

    const UiLang lang = resolveLanguage(languagePref);
    if (lang == UiLang::En) {
        g_activeTranslator = new DictTranslator(&englishDict(), &app);
        app.installTranslator(g_activeTranslator);
    } else if (lang == UiLang::Ja) {
        g_activeTranslator = new DictTranslator(&japaneseDict(), &app);
        app.installTranslator(g_activeTranslator);
    }
}
