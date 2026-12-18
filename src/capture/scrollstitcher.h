#pragma once

#include <QImage>
#include <QRect>
#include <array>
#include <cstdint>
#include <vector>

// 长截图拼接：依次喂入同一区域、内容上下滚动后的截图帧，
// 通过“活跃列识别 + 多尺度容错行特征粗搜索 + 全分辨率像素精验”找出当前画面在已拼接内容中的位置：
// - 自动忽略左右静止侧边栏、右侧/内部滚动条，解决桌面多栏软件无法对齐的问题；
// - 容忍亚像素字体渲染、毛玻璃/半透明背景、阴影、轻微压缩噪点与局部动画；
// - 首尾不随滚动变化的行（吸顶标题栏、底部工具栏）在第一次滚动时识别为固定区域，只保留一份。
class ScrollStitcher {
public:
    enum class Result {
        First,     // 第一帧
        Appended,  // 拼接了新内容（上方或下方）
        Moved,     // 滚动到已截过的位置，没有新内容
        Unchanged, // 画面没有变化
        NoMatch,   // 找不到可信的重叠（滚动太快或内容变化太大）
        Full,      // 已达到最大高度
    };

    static constexpr int kProfileBins = 48;
    static constexpr int kProfileDim = kProfileBins * 3; // R, G, B 均值桶

    // ignoreRight：右侧不参与比较的像素宽度（滚动条滑块会随滚动移动）
    explicit ScrollStitcher(int ignoreRight = 0, int maxHeight = 30000);

    // 连续录帧模式：启用初始小位移预热（等待足够滚动量后再锁定固定栏/侧边栏，避免微动锁错）
    void setStreamMode(bool enabled) { m_streamMode = enabled; }
    bool streamMode() const { return m_streamMode; }

    Result add(const QImage& frame);
    // 结束录制前提交尚未落盘的初始微动帧（若用户只滚了很小一段就点完成）
    void finalize();
    QImage result() const;
    QImage resultPart(int y, int height) const; // 只合成结果的一段（预览用，避免每次合成整张长图）
    int resultHeight() const;
    QRect currentView() const;  // 当前画面的滚动区域在 result() 中的位置
    QRect activeRegion() const; // 识别出的滚动有效区（单帧坐标系）
    int lastScroll() const { return m_lastScroll; } // 上一次滚动位移，向上为负
    int stitchedFrames() const { return m_stitchedFrames; }

private:
    struct Rows {
        std::vector<std::array<uint8_t, kProfileDim>> profile; // 水平下采样 RGB 轮廓
        std::vector<size_t> quantHash;                         // 量化感知哈希（用于重复行降权）
        std::vector<bool> uniform;                             // 近似单色行（空白）
        std::vector<bool> ignore;                              // 可选：不参与匹配评分的行
    };

    Rows analyze(const QImage& img, int x0, int x1) const;
    static double rowProfileMad(const std::array<uint8_t, kProfileDim>& a, const std::array<uint8_t, kProfileDim>& b);
    static double rowProfileSim(const std::array<uint8_t, kProfileDim>& a, const std::array<uint8_t, kProfileDim>& b);

    // 检测水平活跃列区间（自动排除静止左侧边栏 / 右侧面板与滚动条）
    void detectActiveColumns(const QImage& a, const QImage& b, int& x0, int& x1, bool& leftSidebar,
                             bool& rightSidebar) const;
    // 判断整帧或滚动区两行在 [x0, x1) 内是否足够一致（用于固定区检测与精细验证）
    static double fineRowSim(const QImage& a, int ya, const QImage& b, int yb, int x0, int x1);
    // 已知 b 相对 a 滚动了 dy（b[y] ≈ a[y+dy]），找出没有跟着滚动的首尾固定区域
    static void bandsFromShift(const QImage& a, const Rows& ra, const QImage& b, const Rows& rb, int x0, int x1, int dy,
                               int& top, int& bottom);
    // 在 bodyImg[bodyTop .. bodyTop+bodyH) 中查找滚动区域 region 的位置 pos
    bool locate(const QImage& frame, int frameTop, const Rows& region, const QImage& bodyImg, int bodyTop,
                const Rows& bodyRows, int x0, int x1, int from, int to, int& pos, double* outScore = nullptr,
                bool relaxed = false) const;
    // 在 m_body 的 predPos 附近做窄窗口精验，消除连续桥接帧的累积漂移
    bool snapToBody(const QImage& frame, const Rows& region, int predPos, int& snappedPos) const;
    Result commitInitial(const QImage& frame);
    void place(const QImage& frame, const Rows& region, int pos);
    Rows regionRows(const Rows& all) const;
    bool framesNearlySame(const Rows& a, const Rows& b, int bodyOffset) const;

    int m_ignoreRight;
    int m_maxHeight;
    bool m_streamMode = false;

    QImage m_first; // 识别出固定区域之前的第一帧
    QImage m_pendingFrame; // 连续流模式下，尚未达到预热位移阈值的最近一帧
    int m_initNoMatchCount = 0;
    bool m_started = false;

    int m_activeLeft = 0;  // 水平活跃滚动区左边界
    int m_activeRight = 0; // 水平活跃滚动区右边界（不含）
    bool m_hasLeftSidebar = false;
    bool m_hasRightSidebar = false;
    QRgb m_leftSidebarFill = 0xffffffff;
    QRgb m_rightSidebarFill = 0xffffffff;

    int m_top = 0, m_bottom = 0; // 固定区域高度
    QImage m_header, m_footer;
    QImage m_body; // 只含滚动区域内容
    Rows m_bodyRows;
    int m_viewTop = 0; // 当前画面滚动区域在 body 中的位置
    int m_lastScroll = 0;
    int m_stitchedFrames = 0;

    // 连续帧桥接跟踪：记录上一帧原图与位置，高帧率下利用高重叠快速跟踪位移
    QImage m_prevFrame;
    Rows m_prevRegionRows;
    int m_prevPos = 0;
};
