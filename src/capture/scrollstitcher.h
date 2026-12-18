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

    Result add(const QImage& frame);
    QImage result() const;
    QImage resultPart(int y, int height) const; // 只合成结果的一段（预览用，避免每次合成整张长图）
    int resultHeight() const;
    QRect currentView() const;  // 当前画面的滚动区域在 result() 中的位置
    QRect activeRegion() const; // 识别出的滚动有效区（单帧坐标系）
    int lastScroll() const { return m_lastScroll; } // 上一次滚动位移，向上为负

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
    // 在 body 中查找滚动区域 region 的位置 pos（可为负或超出底部，表示露出了新内容）
    bool locate(const QImage& frame, int frameTop, const Rows& region, const QImage& bodyImg, const Rows& bodyRows,
                int x0, int x1, int from, int to, int& pos) const;
    void place(const QImage& frame, const Rows& region, int pos);
    Rows regionRows(const Rows& all) const;
    bool framesNearlySame(const Rows& a, const Rows& b, int bodyOffset) const;

    int m_ignoreRight;
    int m_maxHeight;

    QImage m_first; // 识别出固定区域之前的第一帧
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
};
