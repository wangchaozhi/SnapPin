#pragma once

#include "annotation/tools.h"

#include <QFrame>
#include <QHash>
#include <QPointer>

class ColorPalette;
class QToolButton;
class QUndoStack;

class EditorToolbar : public QFrame {
    Q_OBJECT
public:
    EditorToolbar(QUndoStack* undo, QWidget* parent);
    ~EditorToolbar() override;

    void setCurrentTool(ToolType type);
    Style style() const { return m_style; }
    void setStyle(const Style& style); // 外部改动（滚轮调粗细、选中图形）同步到按钮，不发出 styleChanged
    void setBeautify(bool on);
    // 换到另一个遮罩里显示（跨屏选区时放到选区所在的屏幕），信号连接不变
    void moveToHost(QWidget* host);

signals:
    void toolClicked(ToolType type); // 再次点击当前工具表示取消选择
    void styleChanged(const Style& style);
    void beautifyToggled(bool on);
    void pinRequested();
    void longCaptureRequested();
    void recordRequested();
    void saveRequested();
    void copyRequested();
    void ocrRequested();
    void translateRequested();

protected:
    void hideEvent(QHideEvent* e) override;

private:
    QToolButton* addButton(const QIcon& icon, const QString& tip);
    void applyTheme(); // 按系统深浅色主题设置样式
    void updateStyleButtons();

    QHash<ToolType, QToolButton*> m_toolButtons;
    QToolButton* m_colorButton = nullptr;
    QToolButton* m_fillButton = nullptr;
    QToolButton* m_beautifyButton = nullptr;
    QPointer<ColorPalette> m_palette;
    Style m_style;
};
