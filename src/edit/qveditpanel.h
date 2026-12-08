#ifndef QVEDITPANEL_H
#define QVEDITPANEL_H

#include "qvgraphicsview.h"

#include <QColor>
#include <QIcon>
#include <QList>
#include <QWidget>

#include <array>

class QAction;
class QFrame;
class QGridLayout;
class QHBoxLayout;
class QLabel;
class QMenu;
class QPushButton;
class QResizeEvent;
class QSlider;
class QStackedWidget;
class QToolButton;

class QVEditPanel : public QWidget
{
    Q_OBJECT

public:
    explicit QVEditPanel(QWidget *parent = nullptr);

    void setMode(QVGraphicsView::EditMode mode);
    void setImageSize(const QSize &imageSize);
    void setCropDimensions(const QRect &rect, const QSize &imageSize);
    void setDrawHistoryCount(int count);
    void stepDrawWidth(int delta);

    bool hasChanges() const { return changesPending; }

    int brightness() const;
    int contrast() const;
    int saturation() const;
    int warmth() const;

    QVGraphicsView::DrawSettings drawSettings() const { return currentDrawSettings; }
    QSize minimumSizeHint() const override;

signals:
    void cropAspectRatioChanged(const QSizeF &aspect);
    void resetCropRequested();
    void adjustmentsChanged(int brightness, int contrast, int saturation, int warmth);
    void compareOriginalChanged(bool showOriginal);
    void drawSettingsChanged(const QVGraphicsView::DrawSettings &settings);
    void undoDrawingRequested();
    void clearDrawingsRequested();
    void commitRequested(QVGraphicsView::CommitAction action);
    void cancelRequested();

protected:
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    struct AdjustControl
    {
        QSlider *slider = nullptr;
        QLabel *valueLabel = nullptr;
    };

    enum class ToolIcon { Pen, Line, Rectangle, Ellipse };
    enum class ActionIcon { SaveCopy, Replace };

    void createCropPage();
    void createAdjustPage();
    void createDrawPage();
    void createCommitActions();
    void createAdjustControl(QGridLayout *grid, int row, int columnGroup, const QString &labelText,
                             AdjustControl &control);

    std::array<AdjustControl *, 4> adjustControls();
    void resetAdjustSliders();
    void emitAdjustChanged();
    void setHasChanges(bool modified);
    void updateCommitIcons();
    void updateAdjustLabels();
    void updateDrawWidthLabel();
    void updateReadoutWidths();
    void updateThemeIcons();
    void updateColorButtons();
    void updateResponsiveLayout();
    void setCompactLayout(bool compact);
    void syncDrawActionPlacement();

    static QIcon createToolIcon(ToolIcon type, const QColor &color);
    static QIcon createActionIcon(ActionIcon type, const QColor &color);

    QVGraphicsView::EditMode currentMode = QVGraphicsView::EditMode::Crop;
    QHBoxLayout *mainRowLayout = nullptr;
    QHBoxLayout *compactRowLayout = nullptr;
    QHBoxLayout *drawLayout = nullptr;
    QFrame *commitSeparator = nullptr;
    QWidget *commitContainer = nullptr;
    bool compactLayout = false;
    bool drawActionsInCompactRow = false;

    QStackedWidget *stack = nullptr;

    QWidget *cropPage = nullptr;
    QWidget *adjustPage = nullptr;
    QWidget *drawPage = nullptr;

    QList<QToolButton *> aspectButtons;
    QLabel *cropSizeLabel = nullptr;
    QPushButton *cropResetButton = nullptr;

    AdjustControl brightnessControl;
    AdjustControl contrastControl;
    AdjustControl saturationControl;
    AdjustControl warmthControl;
    QPushButton *compareButton = nullptr;
    QPushButton *resetButton = nullptr;

    QVGraphicsView::DrawSettings currentDrawSettings;
    QList<QToolButton *> toolButtons;
    QList<ToolIcon> toolIconTypes;
    QList<QToolButton *> swatchButtons;
    QList<QColor> presetColors;
    QToolButton *customColorButton = nullptr;
    QSlider *widthSlider = nullptr;
    QLabel *widthValueLabel = nullptr;
    int defaultStrokeWidth = 4;
    bool userCustomizedDrawWidth = false;
    QPushButton *undoButton = nullptr;
    QPushButton *clearButton = nullptr;

    bool changesPending = false;
    QToolButton *cancelButton = nullptr;
    QToolButton *saveButton = nullptr;
    QMenu *saveMenu = nullptr;
    QAction *saveCopyAction = nullptr;
    QAction *replaceOriginalAction = nullptr;
};

#endif // QVEDITPANEL_H
