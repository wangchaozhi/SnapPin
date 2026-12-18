#include "i18n.h"

#include <QCoreApplication>
#include <QHash>
#include <QLocale>
#include <QTranslator>

namespace {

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

            // 工具栏
            {"颜色", QStringLiteral("Color")},
            {"选择颜色", QStringLiteral("Pick Color")},
            {"填充：实心图形 / 文字底色 / 马赛克高斯模糊",
             QStringLiteral("Fill: solid shapes / text background / Gaussian blur mosaic")},
            {"美化：导出时自动添加圆角、阴影与渐变背景 (Ctrl+B)",
             QStringLiteral("Beautify: add rounded corners, shadow & gradient background (Ctrl+B)")},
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
        };
        return kDict.value(QByteArray(sourceText));
    }

    bool isEmpty() const override { return false; }
};

} // namespace

void installAppTranslator(QCoreApplication& app)
{
    const QString forced = qEnvironmentVariable("SNAPPIN_LANG").trimmed().toLower();
    bool useEnglish = false;
    if (forced.startsWith(QLatin1String("en")))
        useEnglish = true;
    else if (forced.startsWith(QLatin1String("zh")))
        useEnglish = false;
    else
        useEnglish = (QLocale::system().language() != QLocale::Chinese);

    if (useEnglish) {
        auto* tr = new EnglishTranslator(&app);
        app.installTranslator(tr);
    }
}
