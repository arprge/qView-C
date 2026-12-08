#include "qveditpanel.h"

#include <array>
#include <cmath>
#include <functional>

#include <QAction>
#include <QButtonGroup>
#include <QColorDialog>
#include <QConicalGradient>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProxyStyle>
#include <QPushButton>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QSlider>
#include <QStackedWidget>
#include <QStyle>
#include <QStyleOptionButton>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace {

constexpr int toolIconSize = 16;
constexpr int actionIconSize = 14;
constexpr int swatchIconSize = 14;
constexpr qreal iconDevicePixelRatio = 2.0;

constexpr int adjustMinimum = -100;
constexpr int adjustMaximum = 100;
constexpr int adjustSingleStep = 1;
constexpr int adjustPageStep = 5;

constexpr int defaultDrawWidth = 4;
constexpr int minimumDrawWidth = 1;
constexpr int maximumDrawWidth = 100;
constexpr int minimumAutoDrawWidth = 2;
constexpr int maximumAutoDrawWidth = 16;
constexpr qreal autoDrawWidthDivisor = 240.0;

constexpr int compactCropWidth = 540;
constexpr int compactAdjustWidth = 660;
constexpr int compactDrawWidth = 680;
constexpr int compactHysteresis = 24;

constexpr int checkerCellCount = 4;
constexpr int readoutPadding = 6;

// QStackedWidget sizes to its largest page by default, which inflates single-row
// modes (Draw/Crop) to the height of the 2-row Adjust page. Size strictly to the active page.
class DynamicStackedWidget : public QStackedWidget
{
public:
    using QStackedWidget::QStackedWidget;

    QSize sizeHint() const override
    {
        return currentWidget() ? currentWidget()->sizeHint() : QStackedWidget::sizeHint();
    }

    QSize minimumSizeHint() const override
    {
        return currentWidget() ? currentWidget()->minimumSizeHint()
                               : QStackedWidget::minimumSizeHint();
    }
};

// Interactive numeric readout label paired with a slider:
// supports mouse-wheel stepping and double-click / middle-click reset.
class ValueReadoutLabel : public QLabel
{
public:
    ValueReadoutLabel(const QString &text, std::function<void(int)> onStep,
                      std::function<void()> onReset, QWidget *parent = nullptr)
        : QLabel(text, parent), stepCallback(std::move(onStep)), resetCallback(std::move(onReset))
    {
        setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
    }

protected:
    void wheelEvent(QWheelEvent *event) override
    {
        const QPoint angleDelta = event->angleDelta();
        const int delta = angleDelta.y() != 0 ? angleDelta.y() : angleDelta.x();
        if (delta == 0 || !stepCallback) {
            event->ignore();
            return;
        }

        const int step = event->modifiers().testFlag(Qt::ShiftModifier) ? adjustPageStep : 1;
        stepCallback(delta > 0 ? step : -step);
        event->accept();
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::MiddleButton && resetCallback) {
            resetCallback();
            event->accept();
            return;
        }
        QLabel::mousePressEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && resetCallback) {
            resetCallback();
            event->accept();
            return;
        }
        QLabel::mouseDoubleClickEvent(event);
    }

private:
    std::function<void(int)> stepCallback;
    std::function<void()> resetCallback;
};

QString effectiveStyleName(const QStyle *style)
{
    while (const auto *proxy = qobject_cast<const QProxyStyle *>(style)) {
        const QStyle *base = proxy->baseStyle();
        if (!base || base == style)
            break;
        style = base;
    }
    return style ? style->objectName().toLower() : QString();
}

bool styleUsesFilledDefaultButton(const QStyle *style)
{
    const QString name = effectiveStyleName(style);
    return name == QStringLiteral("macos") || name == QStringLiteral("windows11");
}

int nativePushButtonHeight(const QWidget *widget, const QString &sampleText)
{
    QStyleOptionButton option;
    option.initFrom(widget);
    option.text = sampleText;
    const QSize textSize = widget->fontMetrics().size(Qt::TextShowMnemonic, sampleText);
    return widget->style()
            ->sizeFromContents(QStyle::CT_PushButton, &option, textSize, widget)
            .height();
}

QPixmap createIconPixmap(int logicalSize)
{
    const int pixelSize = qRound(logicalSize * iconDevicePixelRatio);
    QPixmap pixmap(pixelSize, pixelSize);
    pixmap.setDevicePixelRatio(iconDevicePixelRatio);
    pixmap.fill(Qt::transparent);
    return pixmap;
}

QIcon makeSwatchIcon(const QColor &swatchColor, const QColor &borderColor)
{
    QPixmap pixmap = createIconPixmap(swatchIconSize);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);

    const QRectF swatchRect(1.0, 1.0, swatchIconSize - 2.0, swatchIconSize - 2.0);
    if (swatchColor.alpha() < 255) {
        QPainterPath clip;
        clip.addRoundedRect(swatchRect, 3.0, 3.0);
        painter.save();
        painter.setClipPath(clip);
        painter.fillRect(swatchRect, Qt::white);

        const qreal cellSize = swatchRect.width() / checkerCellCount;
        for (int row = 0; row < checkerCellCount; ++row) {
            for (int column = 0; column < checkerCellCount; ++column) {
                if ((row + column) % 2 == 1) {
                    const QRectF cell(swatchRect.x() + column * cellSize,
                                      swatchRect.y() + row * cellSize, cellSize, cellSize);
                    painter.fillRect(cell, QColor(200, 200, 200));
                }
            }
        }
        painter.restore();
    }

    painter.setPen(QPen(borderColor, 1.0));
    painter.setBrush(swatchColor);
    painter.drawRoundedRect(swatchRect, 3.0, 3.0);

    return QIcon(pixmap);
}

QIcon makeColorWheelIcon(const QColor &borderColor)
{
    QPixmap pixmap = createIconPixmap(swatchIconSize);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);

    const QRectF ringRect(1.0, 1.0, swatchIconSize - 2.0, swatchIconSize - 2.0);
    QConicalGradient gradient(ringRect.center(), 90.0);

    const std::array<QColor, 6> wheelColors = { { QColor(239, 68, 68), QColor(245, 158, 11),
                                                  QColor(234, 179, 8), QColor(16, 185, 129),
                                                  QColor(59, 130, 246), QColor(168, 85, 247) } };
    for (int i = 0; i < static_cast<int>(wheelColors.size()); ++i) {
        const qreal position = static_cast<qreal>(i) / static_cast<qreal>(wheelColors.size());
        gradient.setColorAt(position, wheelColors.at(i));
    }
    gradient.setColorAt(1.0, wheelColors.front());

    painter.setPen(QPen(borderColor, 0.8));
    painter.setBrush(gradient);
    painter.drawEllipse(ringRect);

    return QIcon(pixmap);
}

QFrame *makeVerticalSeparator(QWidget *parent)
{
    auto *separator = new QFrame(parent);
    separator->setFrameShape(QFrame::VLine);
    separator->setFrameShadow(QFrame::Sunken);
    return separator;
}

void setLabelBold(QLabel *label, bool bold)
{
    if (label->font().bold() == bold)
        return;

    QFont font = label->font();
    font.setBold(bold);
    label->setFont(font);
}

// UX-focused, palette-native slider:
// - Bipolar mode fills outward from center (0) instead of filling from minimum, with a clear zero
//   tick and gentle magnetic snap within a few pixels of 0 (bypassed when holding Shift).
// - Optional quadratic curve allocates half the track to fine low-end values (e.g. 1-26 px brush).
// - Grabbing the handle drags without jumping; clicking the track jumps immediately and drags.
// - Holding Shift while dragging engages 0.25x fine-precision mode.
// - Double-clicking or middle-clicking resets to defaultValue; wheel steps by 1 (5 with Shift).
class AdjustSlider : public QSlider
{
public:
    explicit AdjustSlider(int defaultValue, bool bipolar, bool quadraticCurve,
                          Qt::Orientation orientation, QWidget *parent = nullptr)
        : QSlider(orientation, parent),
          defaultValue(defaultValue),
          bipolar(bipolar),
          quadraticCurve(quadraticCurve)
    {
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
    }

    void setDefaultValue(int value)
    {
        defaultValue = value;
        update();
    }

    QSize sizeHint() const override { return QSize(116, 22); }
    QSize minimumSizeHint() const override { return QSize(72, 22); }

protected:
    void paintEvent(QPaintEvent * /*event*/) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        const qreal centerY = height() * 0.5;
        const qreal left = trackLeft();
        const qreal span = trackSpan();
        const qreal handleX = xFromValue(value());

        const QColor windowColor = palette().color(QPalette::Window);
        const bool darkTheme = windowColor.lightness() < 128;
        const bool active = isEnabled();

        // Subtle pill track groove
        QColor grooveColor = palette().color(QPalette::WindowText);
        grooveColor.setAlpha(active ? (darkTheme ? 48 : 38) : 20);
        painter.setPen(Qt::NoPen);
        painter.setBrush(grooveColor);
        painter.drawRoundedRect(QRectF(left, centerY - 2.0, span, 4.0), 2.0, 2.0);

        // Center zero-tick mark for bipolar sliders
        if (bipolar && minimum() < defaultValue && defaultValue < maximum()) {
            const qreal zeroX = xFromValue(defaultValue);
            QColor tickColor = palette().color(QPalette::WindowText);
            tickColor.setAlpha(active ? 115 : 45);
            painter.setPen(QPen(tickColor, 1.0));
            painter.drawLine(QPointF(zeroX, centerY - 5.0), QPointF(zeroX, centerY + 5.0));
        }

        // Active fill bar (from center 0 for bipolar, from left edge for unipolar)
        QColor fillColor = palette().color(active ? QPalette::Active : QPalette::Disabled,
                                           QPalette::Highlight);
        if (!active)
            fillColor.setAlpha(90);

        const qreal fillOrigin = bipolar ? xFromValue(defaultValue) : left;
        const qreal fillStart = qMin(fillOrigin, handleX);
        const qreal fillWidth = qAbs(handleX - fillOrigin);
        if (fillWidth > 0.5) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(fillColor);
            painter.drawRoundedRect(QRectF(fillStart, centerY - 2.0, fillWidth, 4.0), 2.0, 2.0);
        }

        // Crisp circular handle with subtle hover/drag expansion and guaranteed contrast
        const qreal radius = dragging ? 7.0 : (hovered ? 6.5 : 5.75);
        QColor thumbFill =
                darkTheme ? palette().color(QPalette::WindowText) : palette().color(QPalette::Base);
        if (!active)
            thumbFill.setAlpha(130);

        QColor thumbBorder = (hovered || dragging)
                ? fillColor
                : (darkTheme ? windowColor.darker(150) : palette().color(QPalette::Mid));
        if (!active)
            thumbBorder.setAlpha(90);

        painter.setPen(QPen(thumbBorder, (hovered || dragging) ? 1.75 : 1.25));
        painter.setBrush(thumbFill);
        painter.drawEllipse(QPointF(handleX, centerY), radius, radius);
    }

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    void enterEvent(QEvent *event) override
#else
    void enterEvent(QEnterEvent *event) override
#endif
    {
        hovered = true;
        update();
        QSlider::enterEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        hovered = false;
        update();
        QSlider::leaveEvent(event);
    }

    void wheelEvent(QWheelEvent *event) override
    {
        const QPoint angleDelta = event->angleDelta();
        const int delta = angleDelta.y() != 0 ? angleDelta.y() : angleDelta.x();
        if (delta == 0) {
            event->ignore();
            return;
        }

        const int step = event->modifiers().testFlag(Qt::ShiftModifier) ? pageStep() : singleStep();
        setValue(qBound(minimum(), value() + (delta > 0 ? step : -step), maximum()));
        event->accept();
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::MiddleButton) {
            setValue(defaultValue);
            event->accept();
            return;
        }

        if (event->button() == Qt::LeftButton) {
            dragging = true;
            fineDragActive = event->modifiers().testFlag(Qt::ShiftModifier);
            setSliderDown(true);

            const qreal pointerX = event->pos().x();
            const qreal handleX = xFromValue(value());
            if (qAbs(pointerX - handleX) <= handleHitRadius) {
                // Grabbed the handle: preserve offset so there is zero jump on press
                grabOffsetX = pointerX - handleX;
                dragAnchorX = pointerX;
                dragAnchorNorm = normalizedFromValue(value());
            } else {
                // Clicked the track: jump immediately to the pointer position and begin dragging
                grabOffsetX = 0.0;
                const int targetValue = valueFromX(pointerX, !fineDragActive);
                setValue(targetValue);
                dragAnchorX = pointerX;
                dragAnchorNorm = normalizedFromValue(targetValue);
            }

            update();
            event->accept();
            return;
        }

        QSlider::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (dragging) {
            const qreal pointerX = event->pos().x();
            const bool shiftHeld = event->modifiers().testFlag(Qt::ShiftModifier);
            if (shiftHeld != fineDragActive) {
                // Re-anchor smoothly when toggling Shift mid-drag so the value never jumps
                fineDragActive = shiftHeld;
                dragAnchorX = pointerX;
                dragAnchorNorm = normalizedFromValue(value());
                grabOffsetX = pointerX - xFromValue(value());
            }

            if (fineDragActive) {
                const qreal span = qMax(1.0, trackSpan());
                const qreal deltaNorm = ((pointerX - dragAnchorX) / span) * fineDragMultiplier;
                const qreal norm = qBound(0.0, dragAnchorNorm + deltaNorm, 1.0);
                setValue(valueFromNormalized(norm));
            } else {
                setValue(valueFromX(pointerX - grabOffsetX, true));
            }

            event->accept();
            return;
        }

        QSlider::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (dragging && event->button() == Qt::LeftButton) {
            dragging = false;
            fineDragActive = false;
            setSliderDown(false);
            update();
            event->accept();
            return;
        }

        QSlider::mouseReleaseEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            dragging = false;
            fineDragActive = false;
            setSliderDown(false);
            setValue(defaultValue);
            update();
            event->accept();
            return;
        }

        QSlider::mouseDoubleClickEvent(event);
    }

private:
    static constexpr qreal trackPadding = 9.0;
    static constexpr qreal handleHitRadius = 10.0;
    static constexpr qreal zeroSnapPixels = 3.5;
    static constexpr qreal fineDragMultiplier = 0.25;

    qreal trackLeft() const { return trackPadding; }
    qreal trackSpan() const { return qMax(1.0, static_cast<qreal>(width()) - 2.0 * trackPadding); }

    qreal normalizedFromValue(int val) const
    {
        const qreal range = static_cast<qreal>(maximum() - minimum());
        if (range <= 0.0)
            return 0.0;
        const qreal linear = qBound(0.0, static_cast<qreal>(val - minimum()) / range, 1.0);
        return quadraticCurve ? std::sqrt(linear) : linear;
    }

    int valueFromNormalized(qreal norm) const
    {
        const qreal clamped = qBound(0.0, norm, 1.0);
        const qreal mapped = quadraticCurve ? (clamped * clamped) : clamped;
        const qreal range = static_cast<qreal>(maximum() - minimum());
        return qBound(minimum(), minimum() + qRound(mapped * range), maximum());
    }

    qreal xFromValue(int val) const { return trackLeft() + normalizedFromValue(val) * trackSpan(); }

    int valueFromX(qreal x, bool allowSnap) const
    {
        if (allowSnap && bipolar && minimum() < defaultValue && defaultValue < maximum()) {
            const qreal zeroX = xFromValue(defaultValue);
            if (qAbs(x - zeroX) <= zeroSnapPixels)
                return defaultValue;
        }
        return valueFromNormalized((x - trackLeft()) / trackSpan());
    }

    int defaultValue = 0;
    bool bipolar = false;
    bool quadraticCurve = false;
    bool hovered = false;
    bool dragging = false;
    bool fineDragActive = false;
    qreal grabOffsetX = 0.0;
    qreal dragAnchorX = 0.0;
    qreal dragAnchorNorm = 0.0;
};

// Native flat toolbar button matching QPushButton row height across Qt styles and UiScale.
class NativeFlatActionButton : public QToolButton
{
public:
    explicit NativeFlatActionButton(QWidget *parent = nullptr) : QToolButton(parent)
    {
        setAutoRaise(true);
        setToolButtonStyle(Qt::ToolButtonTextOnly);
        setFocusPolicy(Qt::NoFocus);
    }

    QSize sizeHint() const override
    {
        QSize size = QToolButton::sizeHint();
        const int margin = qMax(6, style()->pixelMetric(QStyle::PM_ButtonMargin, nullptr, this));
        const int textWidth = fontMetrics().horizontalAdvance(text());
        size.setWidth(qMax(textWidth + margin * 2, qMin(size.width(), textWidth + margin * 2 + 4)));
        size.setHeight(qMax(size.height(), nativePushButtonHeight(this, text())));
        return size;
    }

    QSize minimumSizeHint() const override { return sizeHint(); }
};

// Compact flat QPushButton without Qt's 80px dialog-button width floor, matching toolbar density.
class CompactFlatButton : public QPushButton
{
public:
    explicit CompactFlatButton(const QString &text, QWidget *parent = nullptr)
        : QPushButton(text, parent)
    {
        setFlat(true);
        setFocusPolicy(Qt::NoFocus);
    }

    QSize sizeHint() const override
    {
        const int margin = qMax(6, style()->pixelMetric(QStyle::PM_ButtonMargin, nullptr, this));
        const int textWidth = fontMetrics().horizontalAdvance(text());
        return QSize(textWidth + margin * 2 + 4, nativePushButtonHeight(this, text()));
    }

    QSize minimumSizeHint() const override { return sizeHint(); }
};

// Native split button for Save Copy… (primary click) + Replace Original (dropdown):
// delegates outer chrome, text rendering, and arrow indicator directly to the active QStyle
// so it looks indistinguishable from native buttons across Fusion, Windows, macOS, and Linux.
class SplitSaveButton : public QToolButton
{
public:
    explicit SplitSaveButton(QWidget *parent = nullptr) : QToolButton(parent)
    {
        setPopupMode(QToolButton::MenuButtonPopup);
        setToolButtonStyle(Qt::ToolButtonTextOnly);
        setAutoRaise(false);
        setFocusPolicy(Qt::NoFocus);
    }

    QSize sizeHint() const override
    {
        QStyleOptionButton btnOpt;
        btnOpt.initFrom(this);
        btnOpt.text = text();
        const QSize textSize = fontMetrics().size(Qt::TextShowMnemonic, text());
        const QSize pushSize =
                style()->sizeFromContents(QStyle::CT_PushButton, &btnOpt, textSize, this);

        QStyleOptionToolButton toolOpt;
        initStyleOption(&toolOpt);
        const int buttonMargin =
                qMax(6, style()->pixelMetric(QStyle::PM_ButtonMargin, &btnOpt, this));
        const int menuWidth =
                qMax(style()->pixelMetric(QStyle::PM_MenuButtonIndicator, &toolOpt, this),
                     qMax(14, fontMetrics().height()));
        const int labelWidth = qMax(pushSize.width(), textSize.width() + buttonMargin * 2 + 4);

        return QSize(labelWidth + menuWidth,
                     qMax(pushSize.height(), QToolButton::sizeHint().height()));
    }

    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent * /*event*/) override
    {
        QStylePainter painter(this);
        QStyleOptionToolButton toolOpt;
        initStyleOption(&toolOpt);

        QStyleOptionButton btnOpt;
        btnOpt.initFrom(this);
        btnOpt.rect = rect();
        btnOpt.state = toolOpt.state;
        btnOpt.features =
                isEnabled() ? QStyleOptionButton::DefaultButton : QStyleOptionButton::None;

        // If only the dropdown menu segment is pressed/open, keep the main button bevel raised
        if ((toolOpt.state & QStyle::State_Sunken)
            && toolOpt.activeSubControls == QStyle::SC_ToolButtonMenu) {
            btnOpt.state &= ~QStyle::State_Sunken;
            btnOpt.state |= QStyle::State_Raised;
        }

        painter.drawControl(QStyle::CE_PushButtonBevel, btnOpt);

        const QRect contentsRect =
                style()->subElementRect(QStyle::SE_PushButtonContents, &btnOpt, this);
        const QRect rawMenuRect = style()->subControlRect(QStyle::CC_ToolButton, &toolOpt,
                                                          QStyle::SC_ToolButtonMenu, this);
        const bool rtl = (layoutDirection() == Qt::RightToLeft);

        int dividerX = 0;
        QRect menuRect;
        QRect labelRect;
        if (!rtl) {
            dividerX = rawMenuRect.isValid()
                    ? rawMenuRect.left()
                    : (contentsRect.right() - qMax(16, fontMetrics().height()));
            menuRect = QRect(dividerX + 1, contentsRect.top(),
                             qMax(1, contentsRect.right() - dividerX), contentsRect.height());
            labelRect = QRect(contentsRect.left(), contentsRect.top(),
                              qMax(1, dividerX - contentsRect.left()), contentsRect.height());
        } else {
            dividerX = rawMenuRect.isValid()
                    ? rawMenuRect.right()
                    : (contentsRect.left() + qMax(16, fontMetrics().height()));
            menuRect = QRect(contentsRect.left(), contentsRect.top(),
                             qMax(1, dividerX - contentsRect.left()), contentsRect.height());
            labelRect = QRect(dividerX + 1, contentsRect.top(),
                              qMax(1, contentsRect.right() - dividerX), contentsRect.height());
        }

        const QColor fg = (isEnabled() && styleUsesFilledDefaultButton(style()))
                ? palette().color(QPalette::HighlightedText)
                : palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled,
                                  QPalette::ButtonText);

        const bool menuOpen = menu() && menu()->isVisible();
        if (isEnabled() && (toolOpt.activeSubControls == QStyle::SC_ToolButtonMenu || menuOpen)) {
            int tintAlpha = 0;
            if (toolOpt.state.testFlag(QStyle::State_Sunken) || menuOpen)
                tintAlpha = 34;
            else if (toolOpt.state.testFlag(QStyle::State_MouseOver))
                tintAlpha = 18;

            if (tintAlpha > 0) {
                QColor tint = fg;
                tint.setAlpha(tintAlpha);
                painter.save();
                painter.setRenderHint(QPainter::Antialiasing);
                painter.setPen(Qt::NoPen);
                painter.setBrush(tint);
                painter.drawRoundedRect(menuRect.adjusted(1, 1, -1, -1), 2.0, 2.0);
                painter.restore();
            }
        }

        QStyleOptionButton labelOpt = btnOpt;
        labelOpt.rect = labelRect;
        labelOpt.text = text();
        painter.drawControl(QStyle::CE_PushButtonLabel, labelOpt);

        QColor dividerColor = fg;
        dividerColor.setAlpha(isEnabled() ? 70 : 45);
        painter.setPen(dividerColor);
        painter.drawLine(dividerX, contentsRect.top() + 2, dividerX, contentsRect.bottom() - 2);

        QStyleOption arrowOpt;
        arrowOpt.initFrom(this);
        arrowOpt.rect = menuRect;
        arrowOpt.state = toolOpt.state;
        arrowOpt.palette.setColor(QPalette::ButtonText, fg);
        arrowOpt.palette.setColor(QPalette::Text, fg);
        painter.drawPrimitive(QStyle::PE_IndicatorArrowDown, arrowOpt);
    }
};

} // namespace

QVEditPanel::QVEditPanel(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("editPanel"));
    setFocusPolicy(Qt::NoFocus);
    setAutoFillBackground(true);
    setBackgroundRole(QPalette::Window);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    auto *topLine = new QFrame(this);
    topLine->setFrameShape(QFrame::HLine);
    topLine->setFrameShadow(QFrame::Sunken);
    rootLayout->addWidget(topLine);

    auto *bodyLayout = new QVBoxLayout();
    bodyLayout->setContentsMargins(10, 5, 10, 5);
    bodyLayout->setSpacing(0);
    rootLayout->addLayout(bodyLayout);

    mainRowLayout = new QHBoxLayout();
    mainRowLayout->setContentsMargins(0, 0, 0, 0);
    mainRowLayout->setSpacing(8);
    bodyLayout->addLayout(mainRowLayout);

    compactRowLayout = new QHBoxLayout();
    compactRowLayout->setContentsMargins(0, 0, 0, 0);
    compactRowLayout->setSpacing(6);
    bodyLayout->addLayout(compactRowLayout);

    stack = new DynamicStackedWidget(this);
    stack->setFocusPolicy(Qt::NoFocus);
    stack->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    mainRowLayout->addWidget(stack, 1);

    createCropPage();
    createAdjustPage();
    createDrawPage();
    createCommitActions();

    updateCommitIcons();
    updateReadoutWidths();
    updateThemeIcons();
    updateColorButtons();
    updateAdjustLabels();
    updateDrawWidthLabel();
    setMode(QVGraphicsView::EditMode::Crop);
}

void QVEditPanel::createCropPage()
{
    struct AspectPreset
    {
        QString label;
        QString tooltip;
        QSizeF ratio;
    };

    const std::array<AspectPreset, 5> presets = {
        { { tr("Free"), tr("Freeform crop (hold Shift for 1:1 square)"), QSizeF(0, 0) },
          { tr("Original"), tr("Lock to original image aspect ratio"), QSizeF(-1, -1) },
          { QStringLiteral("1:1"), tr("Square aspect ratio (1:1)"), QSizeF(1, 1) },
          { QStringLiteral("4:3"),
            tr("Standard aspect ratio (4:3 — click again to flip orientation)"), QSizeF(4, 3) },
          { QStringLiteral("16:9"),
            tr("Widescreen aspect ratio (16:9 — click again to flip orientation)"),
            QSizeF(16, 9) } }
    };

    cropPage = new QWidget(stack);
    auto *controlsRow = new QHBoxLayout(cropPage);
    controlsRow->setContentsMargins(0, 0, 0, 0);
    controlsRow->setSpacing(4);

    auto *aspectGroup = new QButtonGroup(cropPage);
    bool firstPreset = true;
    for (const AspectPreset &preset : presets) {
        auto *button = new QToolButton(cropPage);
        button->setText(preset.label);
        button->setToolTip(preset.tooltip);
        button->setAutoRaise(true);
        button->setCheckable(true);
        button->setFocusPolicy(Qt::NoFocus);
        button->setChecked(firstPreset);
        button->setProperty("baseLabel", preset.label);
        button->setProperty("baseRatio", preset.ratio);
        button->setProperty("flipped", false);
        firstPreset = false;

        aspectGroup->addButton(button);
        aspectButtons.append(button);
        controlsRow->addWidget(button);

        const QSizeF ratio = preset.ratio;
        const bool flippable =
                ratio.width() > 0.0 && ratio.height() > 0.0 && ratio.width() != ratio.height();
        connect(button, &QToolButton::clicked, this, [this, button, ratio, flippable]() {
            const bool alreadyActive =
                    cropPage->property("activeAspectButton").value<QObject *>() == button;
            bool flipped = button->property("flipped").toBool();
            if (flippable && alreadyActive) {
                flipped = !flipped;
                button->setProperty("flipped", flipped);
                button->setText(flipped ? QStringLiteral("%1:%2")
                                                  .arg(qRound(ratio.height()))
                                                  .arg(qRound(ratio.width()))
                                        : button->property("baseLabel").toString());
            }
            cropPage->setProperty("activeAspectButton", QVariant::fromValue<QObject *>(button));

            if (cropResetButton && !ratio.isNull())
                cropResetButton->setEnabled(true);
            emit cropAspectRatioChanged(flipped ? QSizeF(ratio.height(), ratio.width()) : ratio);
        });
    }
    if (!aspectButtons.isEmpty()) {
        cropPage->setProperty("activeAspectButton",
                              QVariant::fromValue<QObject *>(aspectButtons.first()));
    }

    controlsRow->addSpacing(4);
    controlsRow->addWidget(makeVerticalSeparator(cropPage));
    controlsRow->addSpacing(4);

    cropSizeLabel = new QLabel(cropPage);
    cropSizeLabel->setFocusPolicy(Qt::NoFocus);
    cropSizeLabel->setToolTip(tr("Current crop dimensions in pixels"));
    controlsRow->addWidget(cropSizeLabel);

    controlsRow->addStretch();

    cropResetButton = new CompactFlatButton(tr("Reset"), cropPage);
    cropResetButton->setToolTip(tr("Reset crop to full image"));
    cropResetButton->setEnabled(false);
    connect(cropResetButton, &QPushButton::clicked, this, [this]() {
        for (QToolButton *button : aspectButtons) {
            button->setProperty("flipped", false);
            button->setText(button->property("baseLabel").toString());
        }
        if (!aspectButtons.isEmpty()) {
            aspectButtons.first()->setChecked(true);
            cropPage->setProperty("activeAspectButton",
                                  QVariant::fromValue<QObject *>(aspectButtons.first()));
        }
        emit resetCropRequested();
    });
    controlsRow->addWidget(cropResetButton);

    stack->addWidget(cropPage);
}

void QVEditPanel::createCommitActions()
{
    commitSeparator = makeVerticalSeparator(this);
    mainRowLayout->addWidget(commitSeparator);

    commitContainer = new QWidget(this);
    commitContainer->setFocusPolicy(Qt::NoFocus);
    auto *commitLayout = new QHBoxLayout(commitContainer);
    commitLayout->setContentsMargins(0, 0, 0, 0);
    commitLayout->setSpacing(6);

    const QString cancelShortcut = QKeySequence(Qt::Key_Escape).toString(QKeySequence::NativeText);
    cancelButton = new NativeFlatActionButton(commitContainer);
    cancelButton->setObjectName(QStringLiteral("editCancelButton"));
    cancelButton->setText(tr("Cancel"));
    cancelButton->setAccessibleName(tr("Cancel editing"));
    cancelButton->setToolTip(tr("Discard changes (%1)").arg(cancelShortcut));
    connect(cancelButton, &QToolButton::clicked, this, &QVEditPanel::cancelRequested);

    saveButton = new SplitSaveButton(commitContainer);
    saveButton->setObjectName(QStringLiteral("editSaveButton"));
    saveButton->setText(tr("Save Copy…"));
    saveButton->setAccessibleName(tr("Save edited copy"));
    connect(saveButton, &QToolButton::clicked, this,
            [this]() { emit commitRequested(QVGraphicsView::CommitAction::SaveCopy); });

    saveMenu = new QMenu(saveButton);

    saveCopyAction = saveMenu->addAction(tr("Save Copy…"));
    saveCopyAction->setShortcut(QKeySequence(Qt::Key_Return));
    saveCopyAction->setShortcutContext(Qt::WidgetShortcut);
    connect(saveCopyAction, &QAction::triggered, this,
            [this]() { emit commitRequested(QVGraphicsView::CommitAction::SaveCopy); });

    replaceOriginalAction = saveMenu->addAction(tr("Replace Original"));
    replaceOriginalAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return));
    replaceOriginalAction->setShortcutContext(Qt::WidgetShortcut);
    connect(replaceOriginalAction, &QAction::triggered, this,
            [this]() { emit commitRequested(QVGraphicsView::CommitAction::ReplaceOriginal); });

    saveButton->setMenu(saveMenu);

    commitLayout->addWidget(cancelButton, 0, Qt::AlignVCenter);
    commitLayout->addWidget(saveButton, 0, Qt::AlignVCenter);
    mainRowLayout->addWidget(commitContainer, 0, Qt::AlignVCenter);

    setHasChanges(false);
}

void QVEditPanel::createAdjustControl(QGridLayout *grid, int row, int columnGroup,
                                      const QString &labelText, AdjustControl &control)
{
    // Leave column 3 as an explicit visual gutter between the left and right slider columns
    const int baseColumn = columnGroup == 0 ? 0 : 4;

    auto *label = new QLabel(labelText, adjustPage);
    label->setFocusPolicy(Qt::NoFocus);

    control.slider = new AdjustSlider(0, true, false, Qt::Horizontal, adjustPage);
    control.slider->setRange(adjustMinimum, adjustMaximum);
    control.slider->setSingleStep(adjustSingleStep);
    control.slider->setPageStep(adjustPageStep);
    control.slider->setValue(0);
    control.slider->setMinimumWidth(84);
    control.slider->setToolTip(
            tr("%1 — drag to adjust (hold Shift for fine control), scroll to step, double-click to "
               "reset")
                    .arg(labelText));
    control.slider->setFocusPolicy(Qt::NoFocus);

    QSlider *slider = control.slider;
    control.valueLabel = new ValueReadoutLabel(
            QStringLiteral("0"),
            [slider](int delta) {
                slider->setValue(
                        qBound(slider->minimum(), slider->value() + delta, slider->maximum()));
            },
            [slider]() { slider->setValue(0); }, adjustPage);
    control.valueLabel->setToolTip(
            tr("%1 value — scroll to step, double-click to reset to 0").arg(labelText));

    grid->addWidget(label, row, baseColumn);
    grid->addWidget(control.slider, row, baseColumn + 1);
    grid->addWidget(control.valueLabel, row, baseColumn + 2);
    grid->setColumnStretch(baseColumn + 1, 1);

    connect(control.slider, &QSlider::valueChanged, this, &QVEditPanel::emitAdjustChanged);
}

void QVEditPanel::createAdjustPage()
{
    adjustPage = new QWidget(stack);

    auto *rowLayout = new QHBoxLayout(adjustPage);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(10);

    auto *grid = new QGridLayout();
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(4);
    grid->setColumnMinimumWidth(3, 12);

    createAdjustControl(grid, 0, 0, tr("Brightness"), brightnessControl);
    createAdjustControl(grid, 0, 1, tr("Contrast"), contrastControl);
    createAdjustControl(grid, 1, 0, tr("Saturation"), saturationControl);
    createAdjustControl(grid, 1, 1, tr("Warmth"), warmthControl);

    rowLayout->addLayout(grid, 1);
    rowLayout->addWidget(makeVerticalSeparator(adjustPage));

    auto *actions = new QVBoxLayout();
    actions->setContentsMargins(0, 0, 0, 0);
    actions->setSpacing(2);

    compareButton = new CompactFlatButton(tr("Compare"), adjustPage);
    compareButton->setToolTip(tr("Press and hold to view the original image"));
    connect(compareButton, &QPushButton::pressed, this,
            [this]() { emit compareOriginalChanged(true); });
    connect(compareButton, &QPushButton::released, this,
            [this]() { emit compareOriginalChanged(false); });

    resetButton = new CompactFlatButton(tr("Reset"), adjustPage);
    resetButton->setToolTip(tr("Reset all adjustments to 0"));
    connect(resetButton, &QPushButton::clicked, this, [this]() {
        resetAdjustSliders();
        emitAdjustChanged();
    });

    actions->addWidget(compareButton);
    actions->addWidget(resetButton);
    rowLayout->addLayout(actions);

    stack->addWidget(adjustPage);
}

void QVEditPanel::createDrawPage()
{
    struct ToolPreset
    {
        QString label;
        QVGraphicsView::DrawSettings::Tool tool;
        ToolIcon icon;
        QString tooltip;
    };

    const std::array<ToolPreset, 4> tools = {
        { { tr("Pen"), QVGraphicsView::DrawSettings::Tool::Pen, ToolIcon::Pen,
            tr("Pen (freehand)") },
          { tr("Line"), QVGraphicsView::DrawSettings::Tool::Line, ToolIcon::Line,
            tr("Line (hold Shift to snap angle)") },
          { tr("Rectangle"), QVGraphicsView::DrawSettings::Tool::Rectangle, ToolIcon::Rectangle,
            tr("Rectangle (hold Shift for square)") },
          { tr("Ellipse"), QVGraphicsView::DrawSettings::Tool::Ellipse, ToolIcon::Ellipse,
            tr("Ellipse (hold Shift for circle)") } }
    };

    drawPage = new QWidget(stack);

    drawLayout = new QHBoxLayout(drawPage);
    drawLayout->setContentsMargins(0, 0, 0, 0);
    drawLayout->setSpacing(3);

    auto *toolGroup = new QButtonGroup(drawPage);
    for (const ToolPreset &preset : tools) {
        auto *button = new QToolButton(drawPage);
        button->setText(preset.label);
        button->setAccessibleName(preset.label);
        button->setToolButtonStyle(Qt::ToolButtonIconOnly);
        button->setIconSize(QSize(toolIconSize, toolIconSize));
        button->setAutoRaise(true);
        button->setCheckable(true);
        button->setFocusPolicy(Qt::NoFocus);
        button->setChecked(preset.tool == currentDrawSettings.tool);
        button->setToolTip(preset.tooltip);

        toolGroup->addButton(button);
        toolButtons.append(button);
        toolIconTypes.append(preset.icon);
        drawLayout->addWidget(button);

        const auto tool = preset.tool;
        connect(button, &QToolButton::clicked, this, [this, tool]() {
            currentDrawSettings.tool = tool;
            emit drawSettingsChanged(currentDrawSettings);
        });
    }

    drawLayout->addSpacing(4);
    drawLayout->addWidget(makeVerticalSeparator(drawPage));
    drawLayout->addSpacing(4);

    struct ColorPreset
    {
        QColor color;
        QString name;
    };

    const std::array<ColorPreset, 6> colorPresets = { {
            { QColor(QStringLiteral("#EF4444")), tr("Red") },
            { QColor(QStringLiteral("#F59E0B")), tr("Amber") },
            { QColor(QStringLiteral("#10B981")), tr("Green") },
            { QColor(QStringLiteral("#3B82F6")), tr("Blue") },
            { QColor(QStringLiteral("#FFFFFF")), tr("White") },
            { QColor(QStringLiteral("#111111")), tr("Black") },
    } };
    presetColors.clear();
    for (const ColorPreset &preset : colorPresets)
        presetColors.append(preset.color);
    currentDrawSettings.color = presetColors.first();

    auto *colorGroup = new QButtonGroup(drawPage);
    for (int i = 0; i < static_cast<int>(colorPresets.size()); ++i) {
        const QColor swatchColor = colorPresets.at(i).color;
        const QString swatchName = colorPresets.at(i).name;

        auto *swatch = new QToolButton(drawPage);
        swatch->setAutoRaise(true);
        swatch->setCheckable(true);
        swatch->setFocusPolicy(Qt::NoFocus);
        swatch->setIconSize(QSize(swatchIconSize, swatchIconSize));
        swatch->setAccessibleName(swatchName);
        swatch->setToolTip(swatchName);
        swatch->setChecked(i == 0);

        colorGroup->addButton(swatch);
        swatchButtons.append(swatch);
        drawLayout->addWidget(swatch);

        connect(swatch, &QToolButton::clicked, this, [this, swatchColor]() {
            currentDrawSettings.color = swatchColor;
            updateColorButtons();
            emit drawSettingsChanged(currentDrawSettings);
        });
    }

    customColorButton = new QToolButton(drawPage);
    customColorButton->setText(tr("More…"));
    customColorButton->setAccessibleName(tr("Custom color"));
    customColorButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
    customColorButton->setIconSize(QSize(swatchIconSize, swatchIconSize));
    customColorButton->setAutoRaise(true);
    customColorButton->setCheckable(true);
    customColorButton->setFocusPolicy(Qt::NoFocus);
    customColorButton->setToolTip(tr("Pick a custom color…"));
    colorGroup->addButton(customColorButton);
    drawLayout->addWidget(customColorButton);

    connect(customColorButton, &QToolButton::clicked, this, [this]() {
        const QColor color =
                QColorDialog::getColor(currentDrawSettings.color, this, tr("Select Color"),
                                       QColorDialog::ShowAlphaChannel);
        if (color.isValid()) {
            currentDrawSettings.color = color;
            updateColorButtons();
            emit drawSettingsChanged(currentDrawSettings);
        } else {
            updateColorButtons();
        }
    });

    drawLayout->addSpacing(4);
    drawLayout->addWidget(makeVerticalSeparator(drawPage));
    drawLayout->addSpacing(4);

    auto *widthLabel = new QLabel(tr("Size"), drawPage);
    widthLabel->setFocusPolicy(Qt::NoFocus);

    widthSlider = new AdjustSlider(defaultStrokeWidth, false, true, Qt::Horizontal, drawPage);
    widthSlider->setRange(minimumDrawWidth, maximumDrawWidth);
    widthSlider->setSingleStep(1);
    widthSlider->setPageStep(adjustPageStep);
    widthSlider->setValue(currentDrawSettings.width);
    widthSlider->setMinimumWidth(84);
    widthSlider->setMaximumWidth(160);
    widthSlider->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    widthSlider->setToolTip(
            tr("Stroke width — drag (hold Shift for fine control), [ / ] keys, scroll to step, "
               "double-click to reset to %1 px")
                    .arg(defaultStrokeWidth));
    widthSlider->setFocusPolicy(Qt::NoFocus);

    widthValueLabel = new ValueReadoutLabel(
            tr("%1 px").arg(currentDrawSettings.width), [this](int delta) { stepDrawWidth(delta); },
            [this]() {
                if (widthSlider)
                    widthSlider->setValue(defaultStrokeWidth);
            },
            drawPage);
    widthValueLabel->setToolTip(tr("Stroke width — scroll to step, double-click to reset to %1 px")
                                        .arg(defaultStrokeWidth));

    connect(widthSlider, &QSlider::valueChanged, this, [this](int value) {
        userCustomizedDrawWidth = true;
        currentDrawSettings.width = value;
        updateDrawWidthLabel();
        emit drawSettingsChanged(currentDrawSettings);
    });

    drawLayout->addWidget(widthLabel);
    drawLayout->addSpacing(2);
    drawLayout->addWidget(widthSlider, 1);
    drawLayout->addWidget(widthValueLabel);
    drawLayout->addStretch();

    const QString undoShortcut =
            QKeySequence(QKeySequence::Undo).toString(QKeySequence::NativeText);
    const QString redoShortcut =
            QKeySequence(QKeySequence::Redo).toString(QKeySequence::NativeText);
    undoButton = new CompactFlatButton(tr("Undo"), drawPage);
    undoButton->setToolTip(
            tr("Undo last annotation (%1) · Redo (%2)").arg(undoShortcut, redoShortcut));
    undoButton->setEnabled(false);
    connect(undoButton, &QPushButton::clicked, this, &QVEditPanel::undoDrawingRequested);

    clearButton = new CompactFlatButton(tr("Clear"), drawPage);
    clearButton->setToolTip(tr("Remove all annotations"));
    clearButton->setEnabled(false);
    connect(clearButton, &QPushButton::clicked, this, &QVEditPanel::clearDrawingsRequested);

    drawLayout->addWidget(undoButton);
    drawLayout->addWidget(clearButton);

    stack->addWidget(drawPage);
}

void QVEditPanel::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::PaletteChange
        || event->type() == QEvent::ApplicationPaletteChange) {
        updateThemeIcons();
        updateColorButtons();
        updateCommitIcons();
    } else if (event->type() == QEvent::FontChange || event->type() == QEvent::ApplicationFontChange
               || event->type() == QEvent::StyleChange) {
        updateReadoutWidths();
        updateThemeIcons();
        updateCommitIcons();
        updateGeometry();
    }

    QWidget::changeEvent(event);
}

void QVEditPanel::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateResponsiveLayout();
}

void QVEditPanel::setMode(QVGraphicsView::EditMode mode)
{
    QWidget *targetPage = nullptr;

    switch (mode) {
    case QVGraphicsView::EditMode::Crop:
        for (QToolButton *button : aspectButtons) {
            button->setProperty("flipped", false);
            button->setText(button->property("baseLabel").toString());
        }
        if (!aspectButtons.isEmpty()) {
            aspectButtons.first()->setChecked(true);
            cropPage->setProperty("activeAspectButton",
                                  QVariant::fromValue<QObject *>(aspectButtons.first()));
        }
        setHasChanges(false);
        targetPage = cropPage;
        break;
    case QVGraphicsView::EditMode::Adjust:
        resetAdjustSliders();
        updateAdjustLabels();
        targetPage = adjustPage;
        break;
    case QVGraphicsView::EditMode::Draw:
        setDrawHistoryCount(0);
        updateDrawWidthLabel();
        emit drawSettingsChanged(currentDrawSettings);
        targetPage = drawPage;
        break;
    case QVGraphicsView::EditMode::None:
        return;
    }

    currentMode = mode;
    stack->setCurrentWidget(targetPage);
    updateResponsiveLayout();
    stack->updateGeometry();
    updateGeometry();
}

void QVEditPanel::setImageSize(const QSize &imageSize)
{
    defaultStrokeWidth = imageSize.isEmpty()
            ? defaultDrawWidth
            : qBound(minimumAutoDrawWidth,
                     qRound(qMin(imageSize.width(), imageSize.height()) / autoDrawWidthDivisor),
                     maximumAutoDrawWidth);

    if (widthSlider) {
        static_cast<AdjustSlider *>(widthSlider)->setDefaultValue(defaultStrokeWidth);
        widthSlider->setToolTip(
                tr("Stroke width — drag (hold Shift for fine control), [ / ] keys, scroll to step, "
                   "double-click to reset to %1 px")
                        .arg(defaultStrokeWidth));
    }
    if (widthValueLabel) {
        widthValueLabel->setToolTip(
                tr("Stroke width — scroll to step, double-click to reset to %1 px")
                        .arg(defaultStrokeWidth));
    }

    if (!userCustomizedDrawWidth && widthSlider) {
        const QSignalBlocker sliderBlocker(widthSlider);
        widthSlider->setValue(defaultStrokeWidth);
        currentDrawSettings.width = defaultStrokeWidth;
        updateDrawWidthLabel();
        emit drawSettingsChanged(currentDrawSettings);
    }
}

void QVEditPanel::setCropDimensions(const QRect &rect, const QSize &imageSize)
{
    if (!cropSizeLabel || !cropResetButton)
        return;

    if (rect.isEmpty() || imageSize.isEmpty()) {
        cropSizeLabel->clear();
        setLabelBold(cropSizeLabel, false);
        cropResetButton->setEnabled(false);
        setHasChanges(false);
        return;
    }

    const bool modified = rect != QRect(QPoint(0, 0), imageSize);
    cropSizeLabel->setText(tr("%1 × %2 px").arg(rect.width()).arg(rect.height()));
    setLabelBold(cropSizeLabel, modified);

    const bool hasFixedAspectRatio =
            !aspectButtons.isEmpty() && !aspectButtons.first()->isChecked();
    cropResetButton->setEnabled(modified || hasFixedAspectRatio);
    setHasChanges(modified);
}

void QVEditPanel::setDrawHistoryCount(int count)
{
    const bool hasItems = count > 0;
    undoButton->setEnabled(hasItems);
    clearButton->setEnabled(hasItems);
    setHasChanges(hasItems);
}

void QVEditPanel::stepDrawWidth(int delta)
{
    if (!widthSlider || delta == 0)
        return;

    widthSlider->setValue(qBound(minimumDrawWidth, widthSlider->value() + delta, maximumDrawWidth));
}

int QVEditPanel::brightness() const
{
    return brightnessControl.slider->value();
}

int QVEditPanel::contrast() const
{
    return contrastControl.slider->value();
}

int QVEditPanel::saturation() const
{
    return saturationControl.slider->value();
}

int QVEditPanel::warmth() const
{
    return warmthControl.slider->value();
}

std::array<QVEditPanel::AdjustControl *, 4> QVEditPanel::adjustControls()
{
    return { { &brightnessControl, &contrastControl, &saturationControl, &warmthControl } };
}

void QVEditPanel::resetAdjustSliders()
{
    for (AdjustControl *control : adjustControls()) {
        const QSignalBlocker blocker(control->slider);
        control->slider->setValue(0);
    }
}

void QVEditPanel::emitAdjustChanged()
{
    updateAdjustLabels();
    emit adjustmentsChanged(brightness(), contrast(), saturation(), warmth());
}

void QVEditPanel::setHasChanges(bool modified)
{
    changesPending = modified;
    if (!saveButton)
        return;

    saveButton->setEnabled(modified);
    const QString saveShortcut = QKeySequence(Qt::Key_Return).toString(QKeySequence::NativeText);
    const QString replaceShortcut =
            QKeySequence(Qt::CTRL | Qt::Key_Return).toString(QKeySequence::NativeText);
    saveButton->setToolTip(
            modified ? tr("Save edited copy (%1) — click arrow to replace original (%2)")
                               .arg(saveShortcut, replaceShortcut)
                     : tr("Make an edit to save (%1: Save copy · %2: Replace original)")
                               .arg(saveShortcut, replaceShortcut));
}

void QVEditPanel::updateCommitIcons()
{
    const QColor menuIconColor = palette().color(QPalette::Text);
    if (saveCopyAction) {
        saveCopyAction->setIcon(
                QIcon::fromTheme(QStringLiteral("document-save-as"),
                                 createActionIcon(ActionIcon::SaveCopy, menuIconColor)));
    }
    if (replaceOriginalAction) {
        replaceOriginalAction->setIcon(
                QIcon::fromTheme(QStringLiteral("document-save"),
                                 createActionIcon(ActionIcon::Replace, menuIconColor)));
    }
}

void QVEditPanel::updateAdjustLabels()
{
    bool anyModified = false;
    for (const AdjustControl *control : adjustControls()) {
        const int value = control->slider->value();
        control->valueLabel->setText(value > 0 ? QStringLiteral("+%1").arg(value)
                                               : QString::number(value));
        setLabelBold(control->valueLabel, value != 0);
        anyModified = anyModified || value != 0;
    }

    resetButton->setEnabled(anyModified);
    compareButton->setEnabled(anyModified);
    setHasChanges(anyModified);
}

void QVEditPanel::updateDrawWidthLabel()
{
    if (!widthValueLabel)
        return;

    widthValueLabel->setText(tr("%1 px").arg(currentDrawSettings.width));
    setLabelBold(widthValueLabel, currentDrawSettings.width != defaultStrokeWidth);
}

void QVEditPanel::updateReadoutWidths()
{
    QFont boldFont = font();
    boldFont.setBold(true);
    const QFontMetrics boldMetrics(boldFont);
    const int readoutWidth = qMax(boldMetrics.horizontalAdvance(QStringLiteral("+100")),
                                  boldMetrics.horizontalAdvance(QStringLiteral("-100")))
            + readoutPadding;

    for (const AdjustControl *control : adjustControls()) {
        if (control->valueLabel)
            control->valueLabel->setFixedWidth(readoutWidth);
    }

    if (widthValueLabel) {
        const int drawWidth =
                boldMetrics.horizontalAdvance(tr("%1 px").arg(maximumDrawWidth)) + readoutPadding;
        widthValueLabel->setFixedWidth(drawWidth);
    }
}

QSize QVEditPanel::minimumSizeHint() const
{
    const QSize hint = QWidget::minimumSizeHint();
    return QSize(qMin(hint.width(), 440), hint.height());
}

void QVEditPanel::updateResponsiveLayout()
{
    if (!commitContainer || !mainRowLayout || !compactRowLayout)
        return;

    int threshold = compactDrawWidth;
    if (currentMode == QVGraphicsView::EditMode::Crop)
        threshold = compactCropWidth;
    else if (currentMode == QVGraphicsView::EditMode::Adjust)
        threshold = compactAdjustWidth;

    const int currentWidth = width();
    if (currentWidth <= 0)
        return;

    const bool shouldBeCompact = compactLayout ? (currentWidth < threshold + compactHysteresis)
                                               : (currentWidth < threshold);
    setCompactLayout(shouldBeCompact);
    syncDrawActionPlacement();
}

void QVEditPanel::setCompactLayout(bool compact)
{
    if (compactLayout == compact || !commitContainer || !mainRowLayout || !compactRowLayout)
        return;

    compactLayout = compact;

    if (compact) {
        mainRowLayout->removeWidget(commitContainer);
        if (commitSeparator)
            commitSeparator->hide();
        compactRowLayout->addStretch(1);
        compactRowLayout->addWidget(commitContainer, 0, Qt::AlignVCenter);
        if (auto *bodyLayout = qobject_cast<QVBoxLayout *>(compactRowLayout->parent()))
            bodyLayout->setSpacing(5);
    } else {
        syncDrawActionPlacement();
        compactRowLayout->removeWidget(commitContainer);
        while (QLayoutItem *item = compactRowLayout->takeAt(0))
            delete item;
        if (commitSeparator)
            commitSeparator->show();
        mainRowLayout->addWidget(commitContainer, 0, Qt::AlignVCenter);
        if (auto *bodyLayout = qobject_cast<QVBoxLayout *>(compactRowLayout->parent()))
            bodyLayout->setSpacing(0);
    }

    syncDrawActionPlacement();
    updateGeometry();
}

void QVEditPanel::syncDrawActionPlacement()
{
    if (!undoButton || !clearButton || !drawLayout || !compactRowLayout)
        return;

    const bool wantInCompactRow = compactLayout && currentMode == QVGraphicsView::EditMode::Draw;
    if (drawActionsInCompactRow == wantInCompactRow)
        return;

    drawActionsInCompactRow = wantInCompactRow;
    if (wantInCompactRow) {
        drawLayout->removeWidget(undoButton);
        drawLayout->removeWidget(clearButton);
        undoButton->setParent(this);
        clearButton->setParent(this);
        compactRowLayout->insertWidget(0, undoButton, 0, Qt::AlignVCenter);
        compactRowLayout->insertWidget(1, clearButton, 0, Qt::AlignVCenter);
        undoButton->show();
        clearButton->show();
    } else {
        compactRowLayout->removeWidget(undoButton);
        compactRowLayout->removeWidget(clearButton);
        undoButton->setParent(drawPage);
        clearButton->setParent(drawPage);
        drawLayout->addWidget(undoButton);
        drawLayout->addWidget(clearButton);
        undoButton->show();
        clearButton->show();
    }

    drawPage->updateGeometry();
    updateGeometry();
}

void QVEditPanel::updateThemeIcons()
{
    const QColor iconColor = palette().color(QPalette::ButtonText);
    for (int i = 0; i < toolButtons.size() && i < toolIconTypes.size(); ++i)
        toolButtons.at(i)->setIcon(createToolIcon(toolIconTypes.at(i), iconColor));
}

void QVEditPanel::updateColorButtons()
{
    if (!customColorButton)
        return;

    const QColor borderColor = palette().color(QPalette::Mid);
    const QRgb activeColor = currentDrawSettings.color.rgba();
    bool matchedPreset = false;

    for (int i = 0; i < swatchButtons.size() && i < presetColors.size(); ++i) {
        const QColor presetColor = presetColors.at(i);
        const bool active = presetColor.rgba() == activeColor;
        matchedPreset = matchedPreset || active;

        swatchButtons.at(i)->setIcon(makeSwatchIcon(presetColor, borderColor));
        swatchButtons.at(i)->setChecked(active);
    }

    customColorButton->setIcon(matchedPreset
                                       ? makeColorWheelIcon(borderColor)
                                       : makeSwatchIcon(currentDrawSettings.color, borderColor));
    customColorButton->setChecked(!matchedPreset);
}

QIcon QVEditPanel::createToolIcon(ToolIcon type, const QColor &color)
{
    QPixmap pixmap = createIconPixmap(toolIconSize);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);

    switch (type) {
    case ToolIcon::Pen: {
        QPainterPath wave;
        wave.moveTo(2.5, 12.5);
        wave.cubicTo(5.0, 4.5, 9.5, 12.5, 13.5, 3.5);
        painter.drawPath(wave);
        break;
    }
    case ToolIcon::Line:
        painter.drawLine(QPointF(3.0, 13.0), QPointF(13.0, 3.0));
        break;
    case ToolIcon::Rectangle:
        painter.drawRoundedRect(QRectF(2.5, 3.5, 11.0, 9.0), 1.5, 1.5);
        break;
    case ToolIcon::Ellipse:
        painter.drawEllipse(QRectF(2.5, 3.5, 11.0, 9.0));
        break;
    }

    return QIcon(pixmap);
}

QIcon QVEditPanel::createActionIcon(ActionIcon type, const QColor &color)
{
    QPixmap pixmap = createIconPixmap(actionIconSize);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(Qt::NoBrush);

    switch (type) {
    case ActionIcon::SaveCopy: {
        painter.setPen(QPen(color, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawRoundedRect(QRectF(4.5, 2.0, 7.5, 8.0), 1.4, 1.4);
        QPainterPath backSheet;
        backSheet.moveTo(9.0, 12.0);
        backSheet.lineTo(3.4, 12.0);
        backSheet.quadTo(2.0, 12.0, 2.0, 10.6);
        backSheet.lineTo(2.0, 4.5);
        painter.drawPath(backSheet);
        break;
    }
    case ActionIcon::Replace: {
        painter.setPen(QPen(color, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QRectF arcRect(2.2, 2.2, 9.6, 9.6);
        painter.drawArc(arcRect, 35 * 16, 150 * 16);
        painter.drawArc(arcRect, 215 * 16, 150 * 16);

        // Top-right arrowhead
        QPainterPath topArrow;
        topArrow.moveTo(11.6, 2.4);
        topArrow.lineTo(11.5, 5.2);
        topArrow.lineTo(8.8, 5.0);
        painter.drawPath(topArrow);

        // Bottom-left arrowhead
        QPainterPath bottomArrow;
        bottomArrow.moveTo(2.4, 11.6);
        bottomArrow.lineTo(2.5, 8.8);
        bottomArrow.lineTo(5.2, 9.0);
        painter.drawPath(bottomArrow);
        break;
    }
    }

    return QIcon(pixmap);
}
