#pragma once

#include <QDialog>
#include <QString>

class QLabel;
class QPushButton;
class QTimer;

// macOS 屏幕录制权限引导弹窗：检测权限状态、一键直达系统设置、支持重启生效
class ScreenPermissionDialog : public QDialog {
    Q_OBJECT
public:
    explicit ScreenPermissionDialog(const QString& iconPalette = {}, QWidget* parent = nullptr);

private:
    void refreshStatus();
    void openSettings();
    void restartApp();

    QLabel* m_statusBadge = nullptr;
    QPushButton* m_openBtn = nullptr;
    QPushButton* m_restartBtn = nullptr;
    QPushButton* m_laterBtn = nullptr;
    QTimer* m_pollTimer = nullptr;
    bool m_granted = false;
};
