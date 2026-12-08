#include "qveditpanel.h"

#include <array>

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
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyle>
#include <QStyleOptionButton>
#include <QStyleOptionSlider>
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

constexpr int checkerCellCount = 4;
constexpr int readoutPadding = 6;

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

// UX-focused slider:
// - Left-clicking anywhere on the slider jumps straight to that value and drags immediately.
// - Double-clicking or middle-clicking resets the slider to its default value.
// - Mouse wheel steps by 1 unit (or 5 with Shift) for fine precision.
// - Bipolar sliders (with snapToDefault) paint a subtle center zero-tick mark.
class AdjustSlider : public QSlider
{
public:
    explicit AdjustSlider(int defaultValue, bool snapToDefault, Qt::Orientation orientation,
                          QWidget *parent = nullptr)
        : QSlider(orientation, parent), defaultValue(defaultValue), snapToDefault(snapToDefault)
    {
    }

    void setDefaultValue(int value)
    {
        defaultValue = value;
        update();
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        if (snapToDefault && orientation() == Qt::Horizontal && minimum() < defaultValue
            && defaultValue < maximum()) {
            QStyleOptionSlider option;
            initStyleOption(&option);
            const QRect groove = style()->subControlRect(QStyle::CC_Slider, &option,
                                                         QStyle::SC_SliderGroove, this);
            const QRect handle = style()->subControlRect(QStyle::CC_Slider, &option,
                                                         QStyle::SC_SliderHandle, this);
            if (groove.isValid()) {
                const int handleWidth = handle.isValid() ? handle.width() : 0;
                const int span = qMax(1, groove.width() - handleWidth);
                const int centerPos = QStyle::sliderPositionFromValue(
                        minimum(), maximum(), defaultValue, span, option.upsideDown);
                const int tickX = groove.x() + handleWidth / 2 + centerPos;
                const int tickHalfHeight = qMax(4, groove.height() / 2 + 2);
                const int centerY = groove.center().y();

                QPainter painter(this);
                QColor tickColor = palette().color(QPalette::WindowText);
                tickColor.setAlpha(65);
                painter.setPen(tickColor);
                painter.drawLine(tickX, centerY - tickHalfHeight, tickX, centerY + tickHalfHeight);
            }
        }

        QSlider::paintEvent(event);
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
            QStyleOptionSlider option;
            initStyleOption(&option);
            const QRect handleRect = style()->subControlRect(QStyle::CC_Slider, &option,
                                                             QStyle::SC_SliderHandle, this);
            if (!handleRect.contains(event->pos())) {
                trackDragging = true;
                setSliderDown(true);
                setValue(valueFromPoint(event->pos()));
                event->accept();
                return;
            }
        }

        QSlider::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (trackDragging) {
            setValue(valueFromPoint(event->pos()));
            event->accept();
            return;
        }

        QSlider::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (trackDragging && event->button() == Qt::LeftButton) {
            trackDragging = false;
            setSliderDown(false);
            event->accept();
            return;
        }

        QSlider::mouseReleaseEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            trackDragging = false;
            setSliderDown(false);
            setValue(defaultValue);
            event->accept();
            return;
        }

        QSlider::mouseDoubleClickEvent(event);
    }

private:
    int valueFromPoint(const QPoint &position) const
    {
        QStyleOptionSlider option;
        initStyleOption(&option);

        const QRect groove =
                style()->subControlRect(QStyle::CC_Slider, &option, QStyle::SC_SliderGroove, this);
        const QRect handle =
                style()->subControlRect(QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, this);

        const int handleWidth = handle.isValid() ? handle.width() : 0;
        const int grooveLeft = groove.isValid() ? groove.x() : 0;
        const int grooveWidth = groove.isValid() ? groove.width() : width();
        const int span = grooveWidth - handleWidth;
        const int positionInGroove = position.x() - grooveLeft - handleWidth / 2;

        const int val = QStyle::sliderValueFromPosition(minimum(), maximum(), positionInGroove,
                                                        qMax(1, span), option.upsideDown);
        // Snap to default value (0) if within 1 unit to avoid skipping 0 due to pixel
        // discretization
        if (snapToDefault && qAbs(val - defaultValue) <= 1)
            return defaultValue;
        return val;
    }

    int defaultValue = 0;
    bool snapToDefault = false;
    bool trackDragging = false;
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

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    auto *topLine = new QFrame(this);
    topLine->setFrameShape(QFrame::HLine);
    topLine->setFrameShadow(QFrame::Sunken);
    rootLayout->addWidget(topLine);

    auto *contentLayout = new QHBoxLayout();
    contentLayout->setContentsMargins(8, 5, 8, 5);
    contentLayout->setSpacing(6);
    rootLayout->addLayout(contentLayout);

    stack = new QStackedWidget(this);
    stack->setFocusPolicy(Qt::NoFocus);
    contentLayout->addWidget(stack, 1);

    createCropPage();
    createAdjustPage();
    createDrawPage();
    createCommitActions(contentLayout);

    updateCommitIcons();
    updateAdjustReadoutWidths();
    updateThemeIcons();
    updateColorButtons();
    updateAdjustLabels();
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

    controlsRow->addWidget(makeVerticalSeparator(cropPage));

    cropSizeLabel = new QLabel(cropPage);
    cropSizeLabel->setFocusPolicy(Qt::NoFocus);
    cropSizeLabel->setToolTip(tr("Current crop dimensions in pixels"));
    controlsRow->addWidget(cropSizeLabel);

    controlsRow->addStretch();

    cropResetButton = new QPushButton(tr("Reset"), cropPage);
    cropResetButton->setFocusPolicy(Qt::NoFocus);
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

void QVEditPanel::createCommitActions(QHBoxLayout *parentLayout)
{
    parentLayout->addWidget(makeVerticalSeparator(this));

    auto *commitLayout = new QHBoxLayout();
    commitLayout->setContentsMargins(0, 0, 0, 0);
    commitLayout->setSpacing(4);

    const QString cancelShortcut = QKeySequence(Qt::Key_Escape).toString(QKeySequence::NativeText);
    cancelButton = new NativeFlatActionButton(this);
    cancelButton->setObjectName(QStringLiteral("editCancelButton"));
    cancelButton->setText(tr("Cancel"));
    cancelButton->setAccessibleName(tr("Cancel editing"));
    cancelButton->setToolTip(tr("Discard changes (%1)").arg(cancelShortcut));
    connect(cancelButton, &QToolButton::clicked, this, &QVEditPanel::cancelRequested);

    saveButton = new SplitSaveButton(this);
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
    parentLayout->addLayout(commitLayout);

    setHasChanges(false);
}

void QVEditPanel::createAdjustControl(QGridLayout *grid, int row, int columnGroup,
                                      const QString &labelText, AdjustControl &control)
{
    constexpr int columnsPerControl = 3;
    const int baseColumn = columnGroup * columnsPerControl;

    auto *label = new QLabel(labelText, adjustPage);
    label->setFocusPolicy(Qt::NoFocus);

    control.slider = new AdjustSlider(0, true, Qt::Horizontal, adjustPage);
    control.slider->setRange(adjustMinimum, adjustMaximum);
    control.slider->setSingleStep(adjustSingleStep);
    control.slider->setPageStep(adjustPageStep);
    control.slider->setValue(0);
    control.slider->setMinimumWidth(80);
    control.slider->setToolTip(
            tr("%1 — click or drag to adjust, double-click to reset").arg(labelText));
    control.slider->setFocusPolicy(Qt::NoFocus);

    control.valueLabel = new QLabel(QStringLiteral("0"), adjustPage);
    control.valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    control.valueLabel->setFocusPolicy(Qt::NoFocus);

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
    grid->setHorizontalSpacing(6);
    grid->setVerticalSpacing(2);

    createAdjustControl(grid, 0, 0, tr("Brightness"), brightnessControl);
    createAdjustControl(grid, 0, 1, tr("Contrast"), contrastControl);
    createAdjustControl(grid, 1, 0, tr("Saturation"), saturationControl);
    createAdjustControl(grid, 1, 1, tr("Warmth"), warmthControl);

    rowLayout->addLayout(grid, 1);
    rowLayout->addWidget(makeVerticalSeparator(adjustPage));

    auto *actions = new QVBoxLayout();
    actions->setContentsMargins(0, 0, 0, 0);
    actions->setSpacing(2);

    compareButton = new QPushButton(tr("Compare"), adjustPage);
    compareButton->setFocusPolicy(Qt::NoFocus);
    compareButton->setToolTip(tr("Press and hold to view the original image"));
    connect(compareButton, &QPushButton::pressed, this,
            [this]() { emit compareOriginalChanged(true); });
    connect(compareButton, &QPushButton::released, this,
            [this]() { emit compareOriginalChanged(false); });

    resetButton = new QPushButton(tr("Reset"), adjustPage);
    resetButton->setFocusPolicy(Qt::NoFocus);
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

    auto *drawLayout = new QHBoxLayout(drawPage);
    drawLayout->setContentsMargins(0, 0, 0, 0);
    drawLayout->setSpacing(2);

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

    drawLayout->addWidget(makeVerticalSeparator(drawPage));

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

    drawLayout->addWidget(makeVerticalSeparator(drawPage));

    auto *widthLabel = new QLabel(tr("Size"), drawPage);
    widthLabel->setFocusPolicy(Qt::NoFocus);

    widthSlider = new AdjustSlider(defaultStrokeWidth, false, Qt::Horizontal, drawPage);
    widthSlider->setRange(minimumDrawWidth, maximumDrawWidth);
    widthSlider->setSingleStep(1);
    widthSlider->setPageStep(adjustPageStep);
    widthSlider->setValue(currentDrawSettings.width);
    widthSlider->setMinimumWidth(44);
    widthSlider->setMaximumWidth(96);
    widthSlider->setToolTip(
            tr("Stroke width ([ / ] keys or scroll to adjust, double-click to reset to %1 px)")
                    .arg(defaultStrokeWidth));
    widthSlider->setFocusPolicy(Qt::NoFocus);

    widthSpin = new QSpinBox(drawPage);
    widthSpin->setRange(minimumDrawWidth, maximumDrawWidth);
    widthSpin->setValue(currentDrawSettings.width);
    widthSpin->setSuffix(tr(" px"));
    widthSpin->setFocusPolicy(Qt::NoFocus);

    connect(widthSlider, &QSlider::valueChanged, this, [this](int value) {
        const QSignalBlocker blocker(widthSpin);
        widthSpin->setValue(value);
        userCustomizedDrawWidth = true;
        currentDrawSettings.width = value;
        emit drawSettingsChanged(currentDrawSettings);
    });
    connect(widthSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
        const QSignalBlocker blocker(widthSlider);
        widthSlider->setValue(value);
        userCustomizedDrawWidth = true;
        currentDrawSettings.width = value;
        emit drawSettingsChanged(currentDrawSettings);
    });

    drawLayout->addWidget(widthLabel);
    drawLayout->addWidget(widthSlider);
    drawLayout->addWidget(widthSpin);
    drawLayout->addStretch();

    const QString undoShortcut =
            QKeySequence(QKeySequence::Undo).toString(QKeySequence::NativeText);
    const QString redoShortcut =
            QKeySequence(QKeySequence::Redo).toString(QKeySequence::NativeText);
    undoButton = new QPushButton(tr("Undo"), drawPage);
    undoButton->setFocusPolicy(Qt::NoFocus);
    undoButton->setToolTip(
            tr("Undo last annotation (%1) · Redo (%2)").arg(undoShortcut, redoShortcut));
    undoButton->setEnabled(false);
    connect(undoButton, &QPushButton::clicked, this, &QVEditPanel::undoDrawingRequested);

    clearButton = new QPushButton(tr("Clear"), drawPage);
    clearButton->setFocusPolicy(Qt::NoFocus);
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
        updateAdjustReadoutWidths();
        updateThemeIcons();
        updateCommitIcons();
        updateGeometry();
    }

    QWidget::changeEvent(event);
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
        emit drawSettingsChanged(currentDrawSettings);
        targetPage = drawPage;
        break;
    case QVGraphicsView::EditMode::None:
        return;
    }

    // Collapse unused pages so each mode sizes strictly to its own controls
    for (int i = 0; i < stack->count(); ++i) {
        QWidget *page = stack->widget(i);
        const QSizePolicy::Policy policy =
                page == targetPage ? QSizePolicy::Preferred : QSizePolicy::Ignored;
        page->setSizePolicy(policy, policy);
    }

    stack->setCurrentWidget(targetPage);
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
                tr("Stroke width ([ / ] keys or scroll to adjust, double-click to reset to %1 px)")
                        .arg(defaultStrokeWidth));
    }

    if (!userCustomizedDrawWidth && widthSlider && widthSpin) {
        const QSignalBlocker sliderBlocker(widthSlider);
        const QSignalBlocker spinBlocker(widthSpin);
        widthSlider->setValue(defaultStrokeWidth);
        widthSpin->setValue(defaultStrokeWidth);
        currentDrawSettings.width = defaultStrokeWidth;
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
    if (!widthSpin || delta == 0)
        return;

    widthSpin->setValue(qBound(minimumDrawWidth, widthSpin->value() + delta, maximumDrawWidth));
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

void QVEditPanel::updateAdjustReadoutWidths()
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
