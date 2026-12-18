#include "i18n.h"

#include <QCoreApplication>
#include <QHash>
#include <QLocale>
#include <QTranslator>

namespace {

bool shouldUseEnglish()
{
    const QString forced = qEnvironmentVariable("SNAPPIN_LANG").trimmed().toLower();
    if (forced.startsWith(QLatin1String("en")))
        return true;
    if (forced.startsWith(QLatin1String("zh")))
        return false;

    // 优先读取系统首选显示语言（uiLanguages），避免“地区为中国但系统语言设为英文”时误判为中文
    const QStringList uiLangs = QLocale::system().uiLanguages();
    if (!uiLangs.isEmpty()) {
        const QString primary = uiLangs.first().trimmed().toLower();
        return !primary.startsWith(QLatin1String("zh"));
    }
    return QLocale::system().language() != QLocale::Chinese;
}

class EnglishTranslator final : public QTranslator {
public:
    using QTranslator::QTranslator;

    QString translate(const char* /*context*/, const char* sourceText, const char* /*disambiguation*/,
                      int /*n*/) const override
    {
        if (!sourceText)
            return {};
        static const QHash<QByteArray, QString> kDict = {
            // 托盘与主动作
            {"截图", QStringLiteral("Capture")},
            {"录屏 (MP4 / GIF)", QStringLiteral("Record Screen (MP4 / GIF)")},
            {"截图识字", QStringLiteral("OCR Capture")},
            {"截图翻译", QStringLiteral("Translate Capture")},
            {"贴图（剪贴板）", QStringLiteral("Pin from Clipboard")},
            {"隐藏/显示所有贴图", QStringLiteral("Toggle All Pins")},
            {"关闭所有贴图", QStringLiteral("Close All Pins")},
            {"恢复关闭的贴图", QStringLiteral("Restore Closed Pin")},
            {"切换贴图的鼠标穿透", QStringLiteral("Toggle Pin Click-Through")},
            {"截图历史", QStringLiteral("Capture History")},
            {"开机自启", QStringLiteral("Launch at Startup")},
            {"设置...", QStringLiteral("Settings...")},
            {"检查更新...", QStringLiteral("Check for Updates...")},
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
            {"录屏：录制选区生成 MP4 视频或 GIF 动图 (Ctrl+G)",
             QStringLiteral("Record Region to MP4 / GIF (Ctrl+G)")},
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
            {"启动", QStringLiteral("Startup")},
            {"开机时自动启动", QStringLiteral("Launch at login")},
            {"截图时包含鼠标指针", QStringLiteral("Include mouse cursor in screenshots")},
            {"截屏方式：", QStringLiteral("Capture backend:")},
            {"图标配色：", QStringLiteral("Icon palette:")},
            {"保存每次截图到历史", QStringLiteral("Save every capture to history")},
            {"最多保留：", QStringLiteral("Keep at most:")},
            {" 张", QStringLiteral(" items")},
            {"文件名：", QStringLiteral("Filename:")},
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
        return kDict.value(QByteArray(sourceText));
    }

    bool isEmpty() const override { return false; }
};

} // namespace

void installAppTranslator(QCoreApplication& app)
{
    if (shouldUseEnglish()) {
        auto* tr = new EnglishTranslator(&app);
        app.installTranslator(tr);
    }
}
