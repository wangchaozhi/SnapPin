#include "ocrwindow.h"

#include "platform/platform.h"
#include "translate/dictionary.h"
#include "translate/translatetext.h"
#include "translate/translator.h"

#include <QAction>
#include <QClipboard>
#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>

namespace {
// 查找面板打开时在文字上方留出一条，面板放在那里，不挡住文字
class FindTextEdit : public QPlainTextEdit {
public:
    using QPlainTextEdit::QPlainTextEdit;
    using QPlainTextEdit::setViewportMargins;
};

// 并进窗口的标题行：按住拖动窗口
class TitleBar : public QWidget {
public:
    using QWidget::QWidget;

protected:
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton && window()->windowHandle())
            window()->windowHandle()->startSystemMove();
    }
};
} // namespace

OcrWindow::OcrWindow(Translator* translator)
    : QWidget(nullptr, Qt::Window | Qt::WindowStaysOnTopHint)
    , m_status(new QLabel(this))
    , m_edit(new FindTextEdit(this))
    , m_findBar(new QFrame(this))
    , m_findEdit(new QLineEdit(m_findBar))
    , m_replaceEdit(new QLineEdit(m_findBar))
    , m_caseButton(new QToolButton(m_findBar))
    , m_matchLabel(new QLabel(m_findEdit))
    , m_copyButton(new QPushButton(tr("复制全部"), this))
    , m_translator(translator)
    , m_splitter(new QSplitter(this))
{
    setWindowTitle(tr("识别文字 - SnapPin"));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(520, 360);
    // 与贴图同一层，从贴图识别时结果窗口不会被贴图挡住
    setupFloatingWindow(this, FloatingLayer::Pin);
    m_glass = setupGlassBackground(this);
    m_titleMode = setupMergedTitleBar(this);
    if (m_titleMode == TitleBarMode::OwnTitle || m_titleMode == TitleBarMode::OwnFrame) {
        setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false); // 标题行自己避开红绿灯
        m_titleBar = new TitleBar(this);
        m_titleLabel = new QLabel(tr("识别文字"), m_titleBar);
        QFont font = m_titleLabel->font();
        font.setBold(true);
        m_titleLabel->setFont(font);
        auto* titleLayout = new QHBoxLayout(m_titleBar);
        titleLayout->setContentsMargins(0, 0, 0, 0);
        titleLayout->addWidget(m_titleLabel);
        titleLayout->addStretch();
        if (m_titleMode == TitleBarMode::OwnFrame) {
            // 无边框窗口：自己画关闭按钮，边缘可拖动缩放
            auto* closeTitleButton = new QToolButton(m_titleBar);
            closeTitleButton->setText(QStringLiteral("✕"));
            closeTitleButton->setToolTip(tr("关闭"));
            closeTitleButton->setFocusPolicy(Qt::NoFocus);
            closeTitleButton->setStyleSheet(QStringLiteral(
                "QToolButton { border: none; border-radius: 6px; padding: 2px 8px; }"
                "QToolButton:hover { background: #e81123; color: white; }"));
            connect(closeTitleButton, &QToolButton::clicked, this, &QWidget::close);
            titleLayout->addWidget(closeTitleButton);
            setMouseTracking(true);
        }
    }

    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse); // 安装命令可以直接选中复制
    m_edit->setReadOnly(true);
    m_edit->setPlaceholderText(tr("正在识别文字…"));
    m_copyButton->setEnabled(false);
    m_copyButton->setDefault(true);
    connect(m_copyButton, &QPushButton::clicked, this, &OcrWindow::copyAll);
    auto* closeButton = new QPushButton(tr("关闭"), this);
    connect(closeButton, &QPushButton::clicked, this, &QWidget::close);

    auto* buttons = m_buttons = new QHBoxLayout;
    if (m_translator) {
        // 目标语言 + 翻译按钮；语言选项随“设置 → 翻译”里的引擎自动适配，选过的目标语言下次还用
        m_targetCombo = new QComboBox(this);
        m_targetCombo->setToolTip(tr("翻译成"));
        connect(m_targetCombo, &QComboBox::activated, this, [this] {
            Translator::setTargetLanguage(m_targetCombo->currentData().toString());
            if (m_translation && m_translation->isVisible())
                translate();
        });
        m_translateButton = new QPushButton(tr("翻译"), this);
        m_translateButton->setEnabled(false);
        connect(m_translateButton, &QPushButton::clicked, this, &OcrWindow::translate);
        auto* translateAction = new QAction(this);
        translateAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_T));
        connect(translateAction, &QAction::triggered, this, [this] {
            if (m_translateButton->isEnabled())
                translate();
        });
        addAction(translateAction);
        m_translateShortcut = translateAction->shortcut().toString(QKeySequence::NativeText);
        syncTranslateEngine();
        connect(m_translator, &Translator::engineChanged, this, &OcrWindow::syncTranslateEngine);
        buttons->addWidget(m_targetCombo);
        buttons->addWidget(m_translateButton);
    }
    buttons->addStretch();
    buttons->addWidget(m_copyButton);
    buttons->addWidget(closeButton);

    // 查找 / 替换：文本框顶部的面板。Ctrl+F、Ctrl+H 打开，Esc 收起。回车查找下一个，Shift+回车查找上一个
    m_findBar->setObjectName(QStringLiteral("findPanel"));
    m_findEdit->setPlaceholderText(tr("查找"));
    m_replaceEdit->setPlaceholderText(tr("替换为"));
    m_matchLabel->setStyleSheet(QStringLiteral("color:gray;")); // 匹配数显示在查找框里的右侧
    m_matchLabel->setAttribute(Qt::WA_TransparentForMouseEvents);

    auto toolButton = [this](const QString& text, const QString& tip) {
        auto* b = new QToolButton(m_findBar);
        b->setText(text);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        return b;
    };
    m_caseButton->setText(QStringLiteral("Aa"));
    m_caseButton->setToolTip(tr("区分大小写"));
    m_caseButton->setCheckable(true);
    m_caseButton->setAutoRaise(true);
    m_caseButton->setFocusPolicy(Qt::NoFocus);
    QToolButton* prevButton = toolButton(QStringLiteral("↑"), tr("上一个（Shift+回车）"));
    QToolButton* nextButton = toolButton(QStringLiteral("↓"), tr("下一个（回车）"));
    QToolButton* closeFindButton = toolButton(QStringLiteral("✕"), tr("关闭（Esc）"));
    QToolButton* replaceButton = toolButton(tr("替换"), tr("替换当前（回车）"));
    QToolButton* replaceAllButton = toolButton(tr("全部"), tr("全部替换"));
    // 图标按钮统一成方形，替换按钮各占两格，上下两行对齐
    const int side = fontMetrics().height() + 10;
    for (QLineEdit* e : {m_findEdit, m_replaceEdit})
        e->setFixedHeight(side);
    for (QToolButton* b : {m_caseButton, prevButton, nextButton, closeFindButton})
        b->setFixedSize(side, side);
    for (QToolButton* b : {replaceButton, replaceAllButton}) {
        b->setFixedHeight(side);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    connect(prevButton, &QToolButton::clicked, this, [this] { findNext(true); });
    connect(nextButton, &QToolButton::clicked, this, [this] { findNext(false); });
    connect(closeFindButton, &QToolButton::clicked, this, &OcrWindow::hideFindBar);
    connect(replaceButton, &QToolButton::clicked, this, &OcrWindow::replaceOne);
    connect(replaceAllButton, &QToolButton::clicked, this, &OcrWindow::replaceAll);
    connect(m_findEdit, &QLineEdit::returnPressed, this,
            [this] { findNext(QGuiApplication::keyboardModifiers() & Qt::ShiftModifier); });
    connect(m_replaceEdit, &QLineEdit::returnPressed, this, &OcrWindow::replaceOne);
    connect(m_findEdit, &QLineEdit::textChanged, this, [this] {
        // 边输入边定位：从当前选区开头重新找，找不到时停在原处
        QTextCursor c = m_edit->textCursor();
        c.setPosition(c.selectionStart());
        m_edit->setTextCursor(c);
        if (!m_findEdit->text().isEmpty())
            findNext(false);
        updateMatches();
    });
    connect(m_caseButton, &QToolButton::toggled, this, &OcrWindow::updateMatches);
    connect(m_edit, &QPlainTextEdit::textChanged, this, [this] {
        if (m_findBar->isVisible())
            updateMatches();
    });

    auto* findLayout = new QGridLayout(m_findBar);
    findLayout->setContentsMargins(6, 6, 6, 6);
    findLayout->setSpacing(4);
    findLayout->addWidget(m_findEdit, 0, 0);
    findLayout->addWidget(m_caseButton, 0, 1);
    findLayout->addWidget(prevButton, 0, 2);
    findLayout->addWidget(nextButton, 0, 3);
    findLayout->addWidget(closeFindButton, 0, 4);
    findLayout->addWidget(m_replaceEdit, 1, 0);
    findLayout->addWidget(replaceButton, 1, 1, 1, 2);
    findLayout->addWidget(replaceAllButton, 1, 3, 1, 2);
    m_replaceWidgets = {m_replaceEdit, replaceButton, replaceAllButton}; // 替换一行只在 Ctrl+H 时显示
    m_findBar->hide();
    m_edit->installEventFilter(this); // 文本框大小变了，面板跟着调整宽度

    // 划词离线词典浮卡：选中单个英文单词时在光标附近显示音标与中文释义，点空白或按 Esc 自动收起
    m_dictCard = new QFrame(this);
    m_dictCard->setObjectName(QStringLiteral("dictCard"));
    m_dictWord = new QLabel(m_dictCard);
    QFont wordFont = m_dictWord->font();
    wordFont.setBold(true);
    m_dictWord->setFont(wordFont);
    m_dictWord->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_dictPhonetic = new QLabel(m_dictCard);
    m_dictPhonetic->setStyleSheet(QStringLiteral("color:gray;"));
    m_dictBody = new QLabel(m_dictCard);
    m_dictBody->setWordWrap(true);
    m_dictBody->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* dictClose = new QToolButton(m_dictCard);
    dictClose->setText(QStringLiteral("✕"));
    dictClose->setAutoRaise(true);
    dictClose->setFocusPolicy(Qt::NoFocus);
    connect(dictClose, &QToolButton::clicked, this, &OcrWindow::hideDictPopup);
    auto* dictHeader = new QHBoxLayout;
    dictHeader->setContentsMargins(0, 0, 0, 0);
    dictHeader->setSpacing(8);
    dictHeader->addWidget(m_dictWord);
    dictHeader->addWidget(m_dictPhonetic, 1);
    dictHeader->addWidget(dictClose);
    auto* dictLayout = new QVBoxLayout(m_dictCard);
    dictLayout->setContentsMargins(10, 8, 10, 8);
    dictLayout->setSpacing(4);
    dictLayout->addLayout(dictHeader);
    dictLayout->addWidget(m_dictBody);
    m_dictCard->hide();
    connect(m_edit, &QPlainTextEdit::selectionChanged, this, [this] { updateDictPopup(m_edit); });

    auto* findAction = new QAction(this);
    findAction->setShortcut(QKeySequence::Find);
    connect(findAction, &QAction::triggered, this, [this] { showFindBar(false); });
    auto* replaceAction = new QAction(this);
#ifdef Q_OS_MACOS
    replaceAction->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F)); // ⌘H 是系统的“隐藏”
#else
    replaceAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_H));
#endif
    connect(replaceAction, &QAction::triggered, this, [this] { showFindBar(true); });
    addAction(findAction);
    addAction(replaceAction);
    m_findHint = tr("%1 查找，%2 替换").arg(findAction->shortcut().toString(QKeySequence::NativeText),
                                          replaceAction->shortcut().toString(QKeySequence::NativeText));

    auto* layout = new QVBoxLayout(this);
    if (m_titleBar) {
        QMargins margins = layout->contentsMargins();
        margins.setTop(0);
        layout->setContentsMargins(margins);
        layout->addWidget(m_titleBar);
    }
    layout->addWidget(m_status);
    m_splitter->setChildrenCollapsible(false);
    m_splitter->addWidget(m_edit);
    m_splitter->installEventFilter(this); // 文本框随分隔栏移动时，查找面板跟着走
    layout->addWidget(m_splitter, 1);
    layout->addLayout(buttons);
    setStatus(tr("正在识别文字…"), false);
    applyColors();
}

// 毛玻璃背景下文本框和查找面板只留一层淡淡的底色，透出后面的玻璃；跟随系统深浅色切换
void OcrWindow::applyColors()
{
    const QPalette pal = QGuiApplication::palette();
    auto rgba = [](QColor c, int alpha) {
        c.setAlpha(alpha);
        return c.name(QColor::HexArgb);
    };
    const QColor base = pal.color(QPalette::Base);
    const QColor text = pal.color(QPalette::Text);
    const QColor highlight = pal.color(QPalette::Highlight);
    if (m_glass) {
        for (QPlainTextEdit* edit : {m_edit, m_translation}) {
            if (!edit)
                continue;
            QPalette editPal = edit->palette();
            editPal.setColor(QPalette::Base, QColor(rgba(base, 90)));
            edit->setPalette(editPal);
            edit->setFrameShape(QFrame::NoFrame);
        }
    }
    // 查找面板与窗口同一套风格：毛玻璃下是半透明的圆角面板、输入框和扁平按钮
    const bool glass = m_glass;
    m_findBar->setStyleSheet(QStringLiteral(
        "#findPanel { background: %1; border: 1px solid %2; border-radius: 10px; }"
        "#findPanel QLineEdit { background: %3; border: 1px solid %2; border-radius: 6px; padding: 0 6px; }"
        "#findPanel QLineEdit:focus { border: 1px solid %4; }"
        "#findPanel QToolButton { background: transparent; border: none; border-radius: 6px; padding: 0 6px; }"
        "#findPanel QToolButton:hover { background: %5; }"
        "#findPanel QToolButton:pressed, #findPanel QToolButton:checked { background: %6; }")
        .arg(glass ? rgba(base, 110) : pal.color(QPalette::Window).name(), rgba(text, 40),
             glass ? rgba(base, 150) : base.name(), highlight.name(), rgba(text, 25), rgba(highlight, 70)));
    if (m_dictCard) {
        m_dictCard->setStyleSheet(QStringLiteral(
            "#dictCard { background: %1; border: 1px solid %2; border-radius: 10px; }"
            "#dictCard QToolButton { background: transparent; border: none; border-radius: 6px; padding: 1px 5px; }"
            "#dictCard QToolButton:hover { background: %3; }")
            .arg(glass ? rgba(base, 220) : pal.color(QPalette::Window).name(), rgba(text, 45), rgba(text, 25)));
    }
}

void OcrWindow::changeEvent(QEvent* e)
{
    if (e->type() == QEvent::ApplicationPaletteChange) {
        applyColors();
        update();
    }
    QWidget::changeEvent(e);
}

void OcrWindow::setResult(const OcrResult& result)
{
    m_edit->setPlaceholderText(QString());
    if (!result.error.isEmpty()) {
        setStatus(result.error, true);
        return;
    }
    m_edit->setReadOnly(false);
    m_edit->setPlainText(result.text);
    m_copyButton->setEnabled(!result.text.isEmpty());
    if (m_translateButton)
        m_translateButton->setEnabled(!result.text.isEmpty());
    if (result.text.isEmpty())
        setStatus(tr("没有识别到文字"), true);
    else
        setStatus(tr("可以直接修改，选中部分按 Ctrl+C 复制，或点“复制全部”；") + m_findHint, false);
    m_edit->setFocus();
}

void OcrWindow::translate()
{
    const QString text = m_edit->toPlainText().trimmed();
    if (!m_translator || text.isEmpty())
        return;
    if (!m_translation) {
        m_translation = new QPlainTextEdit(m_splitter);
        m_splitter->addWidget(m_translation);
        connect(m_translation, &QPlainTextEdit::selectionChanged, this, [this] { updateDictPopup(m_translation); });
        applyColors();
        m_copyTranslationButton = new QPushButton(tr("复制译文"), this);
        connect(m_copyTranslationButton, &QPushButton::clicked, this, [this] {
            QGuiApplication::clipboard()->setText(m_translation->toPlainText());
            m_copyTranslationButton->setText(tr("已复制"));
            QTimer::singleShot(1500, m_copyTranslationButton,
                               [b = m_copyTranslationButton] { b->setText(tr("复制译文")); });
        });
        m_buttons->insertWidget(m_buttons->indexOf(m_copyButton) + 1, m_copyTranslationButton);
        // 左右对照需要宽一些的窗口，屏幕放得下就加宽
        const QRect avail = screen() ? screen()->availableGeometry() : QRect();
        const int wanted = qMin(900, avail.isValid() ? avail.width() - 40 : 900);
        if (width() < wanted) {
            QRect g = geometry();
            g.setWidth(wanted);
            if (avail.isValid() && g.right() > avail.right())
                g.moveRight(avail.right());
            setGeometry(g);
        }
        m_splitter->setSizes({1, 1});
    }
    m_translation->show();
    m_translation->setReadOnly(true);
    m_translation->clear();
    m_translation->setPlaceholderText(tr("正在翻译…"));
    m_copyTranslationButton->setEnabled(false);
    m_translateButton->setEnabled(false);
    const QString host = m_translator->remoteHost();
    setStatus(host.isEmpty() ? tr("正在用 %1 翻译（本机离线）…").arg(m_translator->engineName())
                             : tr("正在用 %1 翻译，文字会发送到 %2…").arg(m_translator->engineName(), host),
              false);
    const int request = ++m_translateRequest;
    // 整段一起翻译，保留换行，左右两边的行大致对应
    m_translator->translate({text}, m_targetCombo->currentData().toString(), this,
                            [this, request](const TranslateResult& r) {
                                if (request != m_translateRequest)
                                    return;
                                m_translateButton->setEnabled(true);
                                m_translation->setPlaceholderText(QString());
                                if (!r.error.isEmpty()) {
                                    setStatus(tr("翻译失败：%1").arg(r.error), true);
                                    return;
                                }
                                m_translation->setReadOnly(false);
                                m_translation->setPlainText(r.texts.value(0));
                                m_copyTranslationButton->setEnabled(true);
                                setStatus(r.host.isEmpty()
                                              ? tr("译文由 %1 提供，在本机完成，文字没有发出本机").arg(r.engine)
                                              : tr("译文由 %1 提供，原文已发送到 %2").arg(r.engine, r.host),
                                          false);
                            });
}

void OcrWindow::resizeEvent(QResizeEvent* e)
{
    // 宽窗口左右对照，窄窗口上下排列
    m_splitter->setOrientation(width() >= 640 ? Qt::Horizontal : Qt::Vertical);
    QWidget::resizeEvent(e);
}

void OcrWindow::copyAll()
{
    QGuiApplication::clipboard()->setText(m_edit->toPlainText());
    m_copyButton->setText(tr("已复制"));
    QTimer::singleShot(1500, m_copyButton, [b = m_copyButton] { b->setText(tr("复制全部")); });
}

void OcrWindow::setStatus(const QString& text, bool warning)
{
    m_status->setText(text);
    m_status->setStyleSheet(warning ? QStringLiteral("color:#d9822b;") : QStringLiteral("color:gray;"));
}

void OcrWindow::showFindBar(bool replace)
{
    // 选中了一行以内的文字就拿来当查找内容
    const QString selected = m_edit->textCursor().selectedText();
    if (!selected.isEmpty() && !selected.contains(QChar::ParagraphSeparator))
        m_findEdit->setText(selected);
    for (QWidget* w : std::as_const(m_replaceWidgets))
        w->setVisible(replace);
    m_findBar->show();
    m_findBar->raise();
    placeFindBar();
    QLineEdit* target = replace && !m_findEdit->text().isEmpty() ? m_replaceEdit : m_findEdit;
    target->setFocus();
    target->selectAll();
    updateMatches();
}

void OcrWindow::hideFindBar()
{
    m_findBar->hide();
    placeFindBar();
    m_edit->setExtraSelections({});
    m_edit->setFocus();
}

bool OcrWindow::findNext(bool backward)
{
    const QString text = m_findEdit->text();
    if (text.isEmpty())
        return false;
    QTextDocument::FindFlags flags;
    if (backward)
        flags |= QTextDocument::FindBackward;
    if (m_caseButton->isChecked())
        flags |= QTextDocument::FindCaseSensitively;
    QTextDocument* doc = m_edit->document();
    QTextCursor found = doc->find(text, m_edit->textCursor(), flags);
    if (found.isNull()) { // 到头了从另一端接着找
        QTextCursor start(doc);
        if (backward)
            start.movePosition(QTextCursor::End);
        found = doc->find(text, start, flags);
    }
    if (found.isNull())
        return false;
    m_edit->setTextCursor(found);
    updateMatches();
    return true;
}

void OcrWindow::replaceOne()
{
    if (m_edit->isReadOnly() || m_findEdit->text().isEmpty())
        return;
    // 当前选中的正好是查找内容才替换，否则先定位到下一个
    QTextCursor c = m_edit->textCursor();
    const Qt::CaseSensitivity cs = m_caseButton->isChecked() ? Qt::CaseSensitive : Qt::CaseInsensitive;
    if (c.hasSelection() && c.selectedText().compare(m_findEdit->text(), cs) == 0) {
        c.insertText(m_replaceEdit->text());
        m_edit->setTextCursor(c);
    }
    findNext(false);
}

void OcrWindow::replaceAll()
{
    const QString text = m_findEdit->text();
    if (m_edit->isReadOnly() || text.isEmpty())
        return;
    QTextDocument::FindFlags flags;
    if (m_caseButton->isChecked())
        flags |= QTextDocument::FindCaseSensitively;
    QTextDocument* doc = m_edit->document();
    QTextCursor edit(doc);
    edit.beginEditBlock(); // 一次撤销就能恢复
    int count = 0;
    for (QTextCursor c = doc->find(text, 0, flags); !c.isNull(); c = doc->find(text, c, flags)) {
        c.insertText(m_replaceEdit->text());
        ++count;
    }
    edit.endEditBlock();
    updateMatches();
    m_matchLabel->setText(tr("已替换 %1 处").arg(count));
    m_matchLabel->adjustSize();
    m_matchLabel->move(m_findEdit->width() - m_matchLabel->width() - 6,
                       (m_findEdit->height() - m_matchLabel->height()) / 2);
    m_findEdit->setTextMargins(0, 0, m_matchLabel->width() + 4, 0);
}

void OcrWindow::updateMatches()
{
    QList<QTextEdit::ExtraSelection> selections;
    const QString text = m_findEdit->text();
    int current = 0;
    if (m_findBar->isVisible() && !text.isEmpty()) {
        QTextDocument::FindFlags flags;
        if (m_caseButton->isChecked())
            flags |= QTextDocument::FindCaseSensitively;
        const QTextCursor cursor = m_edit->textCursor();
        QTextCharFormat format;
        format.setBackground(QColor(255, 210, 0, 110));
        QTextDocument* doc = m_edit->document();
        for (QTextCursor c = doc->find(text, 0, flags); !c.isNull(); c = doc->find(text, c, flags)) {
            selections.append({c, format});
            if (c.selectionStart() == cursor.selectionStart() && c.selectionEnd() == cursor.selectionEnd())
                current = int(selections.size());
        }
        if (selections.isEmpty())
            m_matchLabel->setText(tr("无结果"));
        else if (current > 0)
            m_matchLabel->setText(QStringLiteral("%1/%2").arg(current).arg(selections.size()));
        else
            m_matchLabel->setText(QString::number(selections.size()));
    } else {
        m_matchLabel->clear();
    }
    m_edit->setExtraSelections(selections);
    m_matchLabel->adjustSize();
    m_matchLabel->move(m_findEdit->width() - m_matchLabel->width() - 6,
                       (m_findEdit->height() - m_matchLabel->height()) / 2);
    m_findEdit->setTextMargins(0, 0, m_matchLabel->text().isEmpty() ? 0 : m_matchLabel->width() + 4, 0);
}

void OcrWindow::placeFindBar()
{
    auto* edit = static_cast<FindTextEdit*>(m_edit);
    if (!m_findBar->isVisible()) {
        edit->setViewportMargins(0, 0, 0, 0);
        return;
    }
    // 与文本框同宽、左右对齐，输入框随宽度伸展
    const QRect r(m_edit->mapTo(this, QPoint(0, 0)), m_edit->size());
    m_findBar->setFixedWidth(r.width());
    m_findBar->adjustSize();
    m_findBar->move(r.topLeft());
    edit->setViewportMargins(0, m_findBar->height() + 6, 0, 0);
}

bool OcrWindow::eventFilter(QObject* watched, QEvent* e)
{
    if ((watched == m_edit || watched == m_splitter) && (e->type() == QEvent::Resize || e->type() == QEvent::Move))
        placeFindBar();
    return QWidget::eventFilter(watched, e);
}

void OcrWindow::showEvent(QShowEvent* e)
{
    // 标题行与系统标题栏同高，文字排在红绿灯右边
    if (m_titleBar) {
        const QMargins insets = titleBarInsets(this);
        m_titleBar->setFixedHeight(insets.top());
        m_titleLabel->setContentsMargins(qMax(2, insets.left() + 10 - layout()->contentsMargins().left()), 0, 0, 0);
    }
    QWidget::showEvent(e);
}

// 无边框窗口（Linux）自己画背景：能透明时是圆角，毛玻璃下只留淡淡的底色
void OcrWindow::paintEvent(QPaintEvent* e)
{
    if (m_titleMode != TitleBarMode::OwnFrame)
        return QWidget::paintEvent(e);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QColor fill = palette().color(QPalette::Window);
    if (m_glass)
        fill.setAlpha(170);
    QColor border = palette().color(QPalette::Text);
    border.setAlpha(50);
    p.setPen(border);
    p.setBrush(fill);
    const qreal radius = testAttribute(Qt::WA_TranslucentBackground) ? 10 : 0;
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
}

Qt::Edges OcrWindow::resizeEdges(const QPoint& pos) const
{
    constexpr int kGrip = 6;
    Qt::Edges edges;
    if (m_titleMode != TitleBarMode::OwnFrame)
        return edges;
    if (pos.x() < kGrip)
        edges |= Qt::LeftEdge;
    if (pos.x() >= width() - kGrip)
        edges |= Qt::RightEdge;
    if (pos.y() < kGrip)
        edges |= Qt::TopEdge;
    if (pos.y() >= height() - kGrip)
        edges |= Qt::BottomEdge;
    return edges;
}

void OcrWindow::mouseMoveEvent(QMouseEvent* e)
{
    const Qt::Edges edges = resizeEdges(e->position().toPoint());
    if (edges == (Qt::LeftEdge | Qt::TopEdge) || edges == (Qt::RightEdge | Qt::BottomEdge))
        setCursor(Qt::SizeFDiagCursor);
    else if (edges == (Qt::RightEdge | Qt::TopEdge) || edges == (Qt::LeftEdge | Qt::BottomEdge))
        setCursor(Qt::SizeBDiagCursor);
    else if (edges & (Qt::LeftEdge | Qt::RightEdge))
        setCursor(Qt::SizeHorCursor);
    else if (edges)
        setCursor(Qt::SizeVerCursor);
    else
        unsetCursor();
    QWidget::mouseMoveEvent(e);
}

void OcrWindow::mousePressEvent(QMouseEvent* e)
{
    const Qt::Edges edges = resizeEdges(e->position().toPoint());
    if (e->button() == Qt::LeftButton && edges && windowHandle()) {
        windowHandle()->startSystemResize(edges);
        return;
    }
    QWidget::mousePressEvent(e);
}

void OcrWindow::syncTranslateEngine()
{
    if (!m_translator || !m_targetCombo || !m_translateButton)
        return;
    const QString desired = m_targetCombo->count() > 0 ? m_targetCombo->currentData().toString()
                                                       : Translator::targetLanguage();
    const QSignalBlocker block(m_targetCombo);
    m_targetCombo->clear();
    for (const TranslateLanguage& l : m_translator->supportedLanguages())
        m_targetCombo->addItem(l.name, l.code);
    const int idx = m_targetCombo->findData(desired);
    m_targetCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    m_translateButton->setToolTip(tr("用 %1 翻译（%2）").arg(m_translator->engineName(), m_translateShortcut));
}

void OcrWindow::updateDictPopup(QPlainTextEdit* source)
{
    if (!m_dictCard || !source)
        return;
    const QTextCursor c = source->textCursor();
    const QString selected = c.selectedText();
    if (selected.isEmpty() || selected.contains(QChar::ParagraphSeparator) || !Dictionary::isLookupWord(selected)) {
        hideDictPopup();
        return;
    }
    const DictEntry entry = Dictionary::instance().lookup(selected);
    if (!entry.isValid()) {
        hideDictPopup();
        return;
    }

    const QString heading = (entry.query.compare(entry.word, Qt::CaseInsensitive) == 0)
                                ? entry.word
                                : QStringLiteral("%1 → %2").arg(entry.query, entry.word);
    m_dictWord->setText(heading);
    QString meta;
    if (!entry.phonetic.isEmpty())
        meta = QStringLiteral("/%1/").arg(entry.phonetic);
    if (!entry.tag.isEmpty())
        meta = meta.isEmpty() ? entry.tag : (meta + QStringLiteral("  ·  ") + entry.tag);
    m_dictPhonetic->setText(meta);
    m_dictBody->setText(entry.translation);

    const int maxW = qBound(220, width() - 28, 360);
    m_dictCard->setMaximumWidth(maxW);
    m_dictCard->adjustSize();
    const QSize cardSize = m_dictCard->sizeHint().boundedTo(QSize(maxW, qMax(120, height() / 2)));
    m_dictCard->resize(cardSize);

    // 定位在选中词下方；下方空间不够就放到上方
    const QRect curRect = source->cursorRect(c);
    const QPoint anchor = source->viewport()->mapTo(this, curRect.bottomLeft());
    int x = qBound(8, anchor.x(), qMax(8, width() - cardSize.width() - 8));
    int y = anchor.y() + 6;
    if (y + cardSize.height() > height() - 8) {
        const QPoint topAnchor = source->viewport()->mapTo(this, curRect.topLeft());
        y = qMax(8, topAnchor.y() - cardSize.height() - 6);
    }
    m_dictCard->move(x, y);
    m_dictCard->show();
    m_dictCard->raise();
}

void OcrWindow::hideDictPopup()
{
    if (m_dictCard)
        m_dictCard->hide();
}

void OcrWindow::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape) {
        if (m_dictCard && m_dictCard->isVisible())
            hideDictPopup();
        else if (m_findBar->isVisible())
            hideFindBar();
        else
            close();
        return;
    }
    QWidget::keyPressEvent(e);
}
