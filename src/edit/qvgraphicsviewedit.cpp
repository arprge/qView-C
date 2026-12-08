#include "qvgraphicsview.h"
#include "qvapplication.h"

#include <array>
#include <cmath>

#include <QColor>
#include <QCursor>
#include <QEvent>
#include <QGraphicsEllipseItem>
#include <QGraphicsItem>
#include <QGraphicsLineItem>
#include <QGraphicsPathItem>
#include <QGraphicsPixmapItem>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QtMath>

namespace {

constexpr int maxAdjustment = 100;
constexpr int maxPreviewDimension = 1920;

constexpr qreal cropHandleHitRadius = 12.0;
constexpr qreal minimumCropSize = 1.0;
// Note: a default-constructed QSizeF is (-1, -1), which means "Original aspect", not "Free"
const QSizeF freeCropAspectRatio(0.0, 0.0);
constexpr qreal minimumCropAspectBaseSize = 16.0;
constexpr qreal cropGridMinimumSize = 24.0;

constexpr qreal drawingZValue = 5.0;
constexpr qreal drawCursorZValue = 12.0;
constexpr qreal clickDotSegment = 0.01;
constexpr qreal degenerateDrawingThreshold = 1.0;
constexpr qreal minPenPointDistance = 0.75;
constexpr qreal minCursorScreenDiameter = 6.0;

constexpr int cropNudgeStep = 1;
constexpr int cropFastNudgeStep = 10;
constexpr int drawWidthFastStep = 5;

constexpr qreal pi = 3.14159265358979323846;
constexpr qreal snapAngleIncrement = pi / 4.0;

QPointF constrainedDrawingTarget(const QPointF &start, const QPointF &current,
                                 QVGraphicsView::DrawSettings::Tool tool)
{
    const QPointF delta = current - start;

    if (tool == QVGraphicsView::DrawSettings::Tool::Line) {
        // Snap the line to the nearest 45-degree angle
        const qreal length = std::hypot(delta.x(), delta.y());
        if (length <= 0.0)
            return current;

        const qreal angle = qAtan2(delta.y(), delta.x());
        const qreal snappedAngle = qRound(angle / snapAngleIncrement) * snapAngleIncrement;
        return start + QPointF(length * qCos(snappedAngle), length * qSin(snappedAngle));
    }

    // Constrain rectangles and ellipses to a square/circle
    const qreal side = qMax(qAbs(delta.x()), qAbs(delta.y()));
    return start + QPointF(delta.x() < 0.0 ? -side : side, delta.y() < 0.0 ? -side : side);
}

} // namespace

void QVGraphicsView::setupEditOverlay()
{
    cropDimItem = new QGraphicsPathItem();
    cropDimItem->setBrush(QColor(0, 0, 0, 135));
    cropDimItem->setPen(Qt::NoPen);
    cropDimItem->setZValue(10);
    cropDimItem->setAcceptedMouseButtons(Qt::NoButton);
    cropDimItem->hide();
    scene()->addItem(cropDimItem);

    cropSelectionItem = new QGraphicsRectItem();
    cropSelectionItem->setBrush(Qt::NoBrush);
    // Crisp 1px white border with a subtle dark hairline behind it for contrast on any image
    QPen cropPen(QColor(255, 255, 255, 235), 1, Qt::SolidLine);
    cropPen.setCosmetic(true);
    cropSelectionItem->setPen(cropPen);
    cropSelectionItem->setZValue(11);
    cropSelectionItem->setAcceptedMouseButtons(Qt::NoButton);
    cropSelectionItem->hide();
    scene()->addItem(cropSelectionItem);

    cropOutlineItem = new QGraphicsRectItem(cropSelectionItem);
    QPen outlinePen(QColor(0, 0, 0, 140), 2.5, Qt::SolidLine);
    outlinePen.setCosmetic(true);
    cropOutlineItem->setPen(outlinePen);
    cropOutlineItem->setBrush(Qt::NoBrush);
    cropOutlineItem->setZValue(-1);
    cropOutlineItem->setAcceptedMouseButtons(Qt::NoButton);

    // Subtle rule-of-thirds composition grid (shown dynamically while dragging)
    cropGridOutlineItem = new QGraphicsPathItem(cropSelectionItem);
    QPen gridOutlinePen(QColor(0, 0, 0, 75), 2, Qt::SolidLine);
    gridOutlinePen.setCosmetic(true);
    cropGridOutlineItem->setPen(gridOutlinePen);
    cropGridOutlineItem->setBrush(Qt::NoBrush);
    cropGridOutlineItem->setZValue(-0.5);
    cropGridOutlineItem->setAcceptedMouseButtons(Qt::NoButton);

    cropGridItem = new QGraphicsPathItem(cropSelectionItem);
    QPen gridPen(QColor(255, 255, 255, 135), 1, Qt::SolidLine);
    gridPen.setCosmetic(true);
    cropGridItem->setPen(gridPen);
    cropGridItem->setBrush(Qt::NoBrush);
    cropGridItem->setZValue(-0.4);
    cropGridItem->setAcceptedMouseButtons(Qt::NoButton);

    // Modern L-shaped corner brackets and slim edge-midpoint bars (constant on-screen size)
    constexpr qreal cornerArm = 14.0;
    constexpr qreal edgeHalfLen = 8.0;
    const auto makeHandlePath = [cornerArm, edgeHalfLen](std::size_t index) {
        QPainterPath path;
        switch (index) {
        case 0: // Top-left corner
            path.moveTo(0.0, cornerArm);
            path.lineTo(0.0, 0.0);
            path.lineTo(cornerArm, 0.0);
            break;
        case 1: // Top edge midpoint
            path.moveTo(-edgeHalfLen, 0.0);
            path.lineTo(edgeHalfLen, 0.0);
            break;
        case 2: // Top-right corner
            path.moveTo(-cornerArm, 0.0);
            path.lineTo(0.0, 0.0);
            path.lineTo(0.0, cornerArm);
            break;
        case 3: // Right edge midpoint
            path.moveTo(0.0, -edgeHalfLen);
            path.lineTo(0.0, edgeHalfLen);
            break;
        case 4: // Bottom-right corner
            path.moveTo(0.0, -cornerArm);
            path.lineTo(0.0, 0.0);
            path.lineTo(-cornerArm, 0.0);
            break;
        case 5: // Bottom edge midpoint
            path.moveTo(-edgeHalfLen, 0.0);
            path.lineTo(edgeHalfLen, 0.0);
            break;
        case 6: // Bottom-left corner
            path.moveTo(cornerArm, 0.0);
            path.lineTo(0.0, 0.0);
            path.lineTo(0.0, -cornerArm);
            break;
        case 7: // Left edge midpoint
            path.moveTo(0.0, -edgeHalfLen);
            path.lineTo(0.0, edgeHalfLen);
            break;
        default:
            break;
        }
        return path;
    };

    const QPen handlePen(QColor(255, 255, 255, 250), 3.0, Qt::SolidLine, Qt::RoundCap,
                         Qt::RoundJoin);
    const QPen handleOutlinePen(QColor(0, 0, 0, 155), 5.0, Qt::SolidLine, Qt::RoundCap,
                                Qt::RoundJoin);

    for (std::size_t i = 0; i < cropHandleItems.size(); ++i) {
        const QPainterPath handlePath = makeHandlePath(i);

        auto *handleItem = new QGraphicsPathItem(handlePath, cropSelectionItem);
        handleItem->setFlag(QGraphicsItem::ItemIgnoresTransformations);
        handleItem->setPen(handlePen);
        handleItem->setBrush(Qt::NoBrush);
        handleItem->setZValue(1.0);
        handleItem->setAcceptedMouseButtons(Qt::NoButton);

        auto *outlineItem = new QGraphicsPathItem(handlePath, handleItem);
        outlineItem->setPen(handleOutlinePen);
        outlineItem->setBrush(Qt::NoBrush);
        outlineItem->setZValue(-1.0);
        outlineItem->setAcceptedMouseButtons(Qt::NoButton);

        cropHandleItems.at(i) = handleItem;
        cropHandleOutlineItems.at(i) = outlineItem;
    }

    // Live brush-size preview ring for Pen mode (exact stroke diameter in scene pixels)
    drawCursorItem = new QGraphicsEllipseItem();
    QPen cursorPen(QColor(255, 255, 255, 230), 1, Qt::SolidLine);
    cursorPen.setCosmetic(true);
    drawCursorItem->setPen(cursorPen);
    drawCursorItem->setBrush(Qt::NoBrush);
    drawCursorItem->setZValue(drawCursorZValue);
    drawCursorItem->setAcceptedMouseButtons(Qt::NoButton);
    drawCursorItem->hide();
    scene()->addItem(drawCursorItem);

    drawCursorOutlineItem = new QGraphicsEllipseItem(drawCursorItem);
    QPen cursorOutlinePen(QColor(0, 0, 0, 160), 2.5, Qt::SolidLine);
    cursorOutlinePen.setCosmetic(true);
    drawCursorOutlineItem->setPen(cursorOutlinePen);
    drawCursorOutlineItem->setBrush(Qt::NoBrush);
    drawCursorOutlineItem->setZValue(-1);
    drawCursorOutlineItem->setAcceptedMouseButtons(Qt::NoButton);

    adjustPreviewTimer = new QTimer(this);
    adjustPreviewTimer->setSingleShot(true);
    adjustPreviewTimer->setInterval(12);
    connect(adjustPreviewTimer, &QTimer::timeout, this, &QVGraphicsView::applyAdjustPreview);
}

void QVGraphicsView::leaveEvent(QEvent *event)
{
    QGraphicsView::leaveEvent(event);
    hideDrawCursor();
}

void QVGraphicsView::updateEditEnterCursor()
{
    if (editMode == EditMode::Draw) {
        viewport()->setCursor(Qt::CrossCursor);
        updateDrawCursor(mapToScene(viewport()->mapFromGlobal(QCursor::pos())));
    } else if (editMode == EditMode::Crop) {
        updateCropCursor(cropHandleAt(mapToScene(viewport()->mapFromGlobal(QCursor::pos()))));
    } else {
        viewport()->setCursor(Qt::ArrowCursor);
    }
}

bool QVGraphicsView::handleEditMousePress(QMouseEvent *event)
{
    if (editMode == EditMode::Crop && event->button() == Qt::LeftButton) {
        const QPointF scenePos = mapToScene(event->pos());
        cropDragHandle = cropHandleAt(scenePos);
        if (cropDragHandle != CropHandles(CropHandle::None)) {
            cropDragging = true;
            cropDragStartScene = scenePos;
            cropRectAtDragStart = cropRect;
            updateCropCursor(cropDragHandle);
            updateCropOverlay();
        }
        event->accept();
        return true;
    }

    if (editMode == EditMode::Draw && event->button() == Qt::LeftButton) {
        const QPointF scenePos = mapToScene(event->pos());
        updateDrawCursor(scenePos);
        beginDrawing(scenePos);
        event->accept();
        return true;
    }

    return false;
}

bool QVGraphicsView::handleEditMouseMove(QMouseEvent *event)
{
    if (editMode == EditMode::Crop && event->buttons() == Qt::NoButton)
        updateCropCursor(cropHandleAt(mapToScene(event->pos())));

    if (editMode == EditMode::Crop && cropDragging) {
        dragCropTo(mapToScene(event->pos()), event->modifiers().testFlag(Qt::ShiftModifier));
        event->accept();
        return true;
    }

    if (editMode == EditMode::Draw) {
        const QPointF scenePos = mapToScene(event->pos());
        updateDrawCursor(scenePos);
        if (isDrawing) {
            updateDrawing(scenePos, event->modifiers().testFlag(Qt::ShiftModifier));
            event->accept();
            return true;
        }
    }

    return false;
}

bool QVGraphicsView::handleEditMouseRelease(QMouseEvent *event)
{
    if (editMode == EditMode::Crop && event->button() == Qt::LeftButton) {
        const bool wasDragging = cropDragging;
        if (cropDragging)
            dragCropTo(mapToScene(event->pos()), event->modifiers().testFlag(Qt::ShiftModifier));
        cropDragging = false;
        cropDragHandle = CropHandle::None;
        if (wasDragging)
            updateCropOverlay();
        updateCropCursor(cropHandleAt(mapToScene(event->pos())));
        event->accept();
        return true;
    }

    if (editMode == EditMode::Draw && event->button() == Qt::LeftButton && isDrawing) {
        const QPointF scenePos = mapToScene(event->pos());
        finishDrawing(scenePos, event->modifiers().testFlag(Qt::ShiftModifier));
        updateDrawCursor(scenePos);
        event->accept();
        return true;
    }

    return false;
}

bool QVGraphicsView::handleEditShortcutOverride(QEvent *event)
{
    if (event->type() != QEvent::ShortcutOverride || !isEditing())
        return false;

    auto *keyEvent = static_cast<QKeyEvent *>(event);
    const Qt::KeyboardModifiers baseModifiers = keyEvent->modifiers() & ~Qt::KeypadModifier;
    const bool isCommitEnter =
            (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter)
            && (baseModifiers == Qt::NoModifier || baseModifiers == Qt::ControlModifier);
    const bool isCropNudge = editMode == EditMode::Crop
            && (keyEvent->key() == Qt::Key_Left || keyEvent->key() == Qt::Key_Right
                || keyEvent->key() == Qt::Key_Up || keyEvent->key() == Qt::Key_Down)
            && (baseModifiers == Qt::NoModifier || baseModifiers == Qt::ShiftModifier);
    const bool isDrawShortcut = editMode == EditMode::Draw
            && (keyEvent->matches(QKeySequence::Undo) || keyEvent->matches(QKeySequence::Redo)
                || (keyEvent->key() == Qt::Key_Y && baseModifiers == Qt::ControlModifier)
                || ((keyEvent->key() == Qt::Key_BracketLeft
                     || keyEvent->key() == Qt::Key_BracketRight)
                    && (baseModifiers == Qt::NoModifier || baseModifiers == Qt::ShiftModifier)));

    if (isCommitEnter || keyEvent->key() == Qt::Key_Escape || isCropNudge || isDrawShortcut) {
        keyEvent->accept();
        return true;
    }

    return false;
}

void QVGraphicsView::keyPressEvent(QKeyEvent *event)
{
    if (isEditing()) {
        const bool isEnterKey = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;

        if (isEnterKey) {
            if (event->modifiers().testFlag(Qt::ControlModifier))
                emit commitRequested(CommitAction::ReplaceOriginal);
            else
                emit commitRequested(CommitAction::SaveCopy);

            event->accept();
            return;
        }

        if (event->key() == Qt::Key_Escape) {
            cancelEdit();
            event->accept();
            return;
        }

        if (editMode == EditMode::Crop && hasCropSelection) {
            const int step = event->modifiers().testFlag(Qt::ShiftModifier) ? cropFastNudgeStep
                                                                            : cropNudgeStep;
            qreal dx = 0.0;
            qreal dy = 0.0;
            if (event->key() == Qt::Key_Left)
                dx = -step;
            else if (event->key() == Qt::Key_Right)
                dx = step;
            else if (event->key() == Qt::Key_Up)
                dy = -step;
            else if (event->key() == Qt::Key_Down)
                dy = step;

            if (dx != 0.0 || dy != 0.0) {
                const QRectF bounds = loadedPixmapItem->boundingRect();
                cropRect = dragCropMove(cropRect, bounds, dx, dy);
                updateCropOverlay();
                event->accept();
                return;
            }
        }

        if (editMode == EditMode::Draw) {
            if (event->matches(QKeySequence::Undo)) {
                undoLastDrawing();
                event->accept();
                return;
            }
            if (event->matches(QKeySequence::Redo)
                || (event->key() == Qt::Key_Y
                    && (event->modifiers() & ~Qt::KeypadModifier) == Qt::ControlModifier)) {
                redoLastDrawing();
                event->accept();
                return;
            }
            if (event->key() == Qt::Key_BracketLeft || event->key() == Qt::Key_BracketRight) {
                const int step =
                        event->modifiers().testFlag(Qt::ShiftModifier) ? drawWidthFastStep : 1;
                emit drawWidthStepRequested(event->key() == Qt::Key_BracketRight ? step : -step);
                event->accept();
                return;
            }
        }
    }

    QGraphicsView::keyPressEvent(event);
}

void QVGraphicsView::clearEditBuffers()
{
    adjustPreviewTimer->stop();
    editBasePixmap = QPixmap();
    editBaseImage = QImage();
    editPreviewImage = QImage();
    pendingBrightness = 0;
    pendingContrast = 0;
    pendingSaturation = 0;
    pendingWarmth = 0;
    adjustComparingOriginal = false;
}

bool QVGraphicsView::hasPendingAdjustments() const
{
    return pendingBrightness != 0 || pendingContrast != 0 || pendingSaturation != 0
            || pendingWarmth != 0;
}

void QVGraphicsView::showPixmap(const QPixmap &pixmap)
{
    loadedPixmapItem->setScale(1.0);
    loadedPixmapItem->setPixmap(pixmap);
    scaledSize = loadedPixmapItem->boundingRect().size().toSize();
}

bool QVGraphicsView::beginEdit(EditMode mode)
{
    if (mode == EditMode::None) {
        cancelEdit();
        return false;
    }

    const QVImageCore::FileDetails &fileDetails = getCurrentFileDetails();
    if (!fileDetails.isPixmapLoaded || fileDetails.isMovieLoaded)
        return false;

    if (isEditing())
        cancelEdit();

    makeUnscaled();
    isOriginalSize = false;

    clearEditBuffers();

    cropDimItem->hide();
    cropSelectionItem->hide();
    cropAspectRatio = freeCropAspectRatio;
    cropDragging = false;
    cropDragHandle = CropHandle::None;
    hasCropSelection = false;
    clearDrawings();

    mousePressButton = Qt::NoButton;
    mousePressModifiers = Qt::NoModifier;

    editMode = mode;
    setRenderHint(QPainter::Antialiasing, editMode == EditMode::Draw || editMode == EditMode::Crop);

    switch (editMode) {
    case EditMode::Crop:
        setDragMode(QGraphicsView::NoDrag);
        viewport()->setMouseTracking(true);
        viewport()->setCursor(Qt::ArrowCursor);

        // Start with the borders on the image edges; the user drags them inward
        cropRect = loadedPixmapItem->boundingRect();
        hasCropSelection = true;
        updateCropOverlay();
        break;
    case EditMode::Adjust:
        editBasePixmap = imageCore.getLoadedPixmap();
        editBaseImage = editBasePixmap.toImage();
        if (editBaseImage.width() > maxPreviewDimension
            || editBaseImage.height() > maxPreviewDimension) {
            editPreviewImage = editBaseImage.scaled(maxPreviewDimension, maxPreviewDimension,
                                                    Qt::KeepAspectRatio, Qt::SmoothTransformation);
        } else {
            editPreviewImage = editBaseImage;
        }
        showPixmap(editBasePixmap);
        setDragMode(QGraphicsView::ScrollHandDrag);
        viewport()->setCursor(Qt::ArrowCursor);
        break;
    case EditMode::Draw:
        setDragMode(QGraphicsView::NoDrag);
        viewport()->setMouseTracking(true);
        viewport()->setCursor(Qt::CrossCursor);
        updateDrawCursor(mapToScene(viewport()->mapFromGlobal(QCursor::pos())));
        break;
    case EditMode::None:
        break;
    }

    emit editModeChanged(editMode);
    return true;
}

QPixmap QVGraphicsView::renderEditedPixmap() const
{
    if (!isEditing())
        return {};

    switch (editMode) {
    case EditMode::Crop: {
        const QRect pixelRect = cropPixelRect();
        if (pixelRect.width() < 1 || pixelRect.height() < 1)
            return {};
        // Borders still on the image edges: nothing to crop
        if (pixelRect == QRect(QPoint(0, 0), getLoadedPixmap().size()))
            return {};
        return getLoadedPixmap().copy(pixelRect);
    }
    case EditMode::Adjust:
        if (!hasPendingAdjustments())
            return {};
        return QPixmap::fromImage(QVImageCore::applyAdjustments(editBaseImage, pendingBrightness,
                                                                pendingContrast, pendingSaturation,
                                                                pendingWarmth));
    case EditMode::Draw:
        if (drawingItems.isEmpty())
            return {};
        return flattenDrawings();
    case EditMode::None:
        return {};
    }

    return {};
}

void QVGraphicsView::finishEditCommit(const QPixmap &editedPixmap)
{
    if (!isEditing() || editedPixmap.isNull())
        return;

    const bool wasCrop = editMode == EditMode::Crop;
    imageCore.setLoadedPixmap(editedPixmap);
    showPixmap(editedPixmap);
    resetEditState();

    if (wasCrop) {
        resetScale();
        emit updatedLoadedPixmapItem();
    } else if (qvGetSettingBool(ScalingEnabled) && !isOriginalSize) {
        expensiveScaleTimerNew->start();
    }
}

bool QVGraphicsView::applyEdit()
{
    const QPixmap editedPixmap = renderEditedPixmap();
    if (editedPixmap.isNull())
        return false;

    finishEditCommit(editedPixmap);
    return true;
}

void QVGraphicsView::cancelEdit()
{
    if (!isEditing())
        return;

    if (editMode == EditMode::Adjust && !editBasePixmap.isNull()) {
        imageCore.setLoadedPixmap(editBasePixmap);
        showPixmap(editBasePixmap);
    }

    resetEditState();

    if (qvGetSettingBool(ScalingEnabled) && !isOriginalSize)
        expensiveScaleTimerNew->start();
}

void QVGraphicsView::setAdjustPreview(int brightness, int contrast, int saturation, int warmth)
{
    if (editMode != EditMode::Adjust)
        return;

    pendingBrightness = qBound(-maxAdjustment, brightness, maxAdjustment);
    pendingContrast = qBound(-maxAdjustment, contrast, maxAdjustment);
    pendingSaturation = qBound(-maxAdjustment, saturation, maxAdjustment);
    pendingWarmth = qBound(-maxAdjustment, warmth, maxAdjustment);

    if (!adjustComparingOriginal && !adjustPreviewTimer->isActive())
        adjustPreviewTimer->start();
}

void QVGraphicsView::setAdjustCompareOriginal(bool showOriginal)
{
    if (editMode != EditMode::Adjust || editBasePixmap.isNull())
        return;

    adjustComparingOriginal = showOriginal;
    if (showOriginal) {
        adjustPreviewTimer->stop();
        showPixmap(editBasePixmap);
    } else {
        applyAdjustPreview();
    }
}

void QVGraphicsView::setDrawSettings(const DrawSettings &settings)
{
    drawSettings = settings;
    if (editMode == EditMode::Draw) {
        const QPoint viewportPos = viewport()->mapFromGlobal(QCursor::pos());
        if (viewport()->rect().contains(viewportPos))
            updateDrawCursor(mapToScene(viewportPos));
        else
            hideDrawCursor();
    }
}

void QVGraphicsView::undoLastDrawing()
{
    if (drawingItems.isEmpty())
        return;

    QGraphicsItem *item = drawingItems.takeLast();
    item->hide();
    redoDrawingItems.append(item);
    emit drawingCountChanged(drawingItems.size());
}

void QVGraphicsView::redoLastDrawing()
{
    if (redoDrawingItems.isEmpty())
        return;

    QGraphicsItem *item = redoDrawingItems.takeLast();
    item->show();
    drawingItems.append(item);
    emit drawingCountChanged(drawingItems.size());
}

void QVGraphicsView::clearRedoDrawings()
{
    qDeleteAll(redoDrawingItems);
    redoDrawingItems.clear();
}

void QVGraphicsView::updateDrawCursor(const QPointF &scenePos)
{
    if (!drawCursorItem || !drawCursorOutlineItem)
        return;

    if (editMode != EditMode::Draw || drawSettings.tool != DrawSettings::Tool::Pen) {
        hideDrawCursor();
        return;
    }

    const qreal scale = qMax(qAbs(transform().m11()), 0.0001);
    const qreal diameter = qMax(1.0, static_cast<qreal>(drawSettings.width));
    if (diameter * scale < minCursorScreenDiameter) {
        hideDrawCursor();
        return;
    }

    const qreal radius = diameter / 2.0;
    const QRectF ringRect(-radius, -radius, diameter, diameter);
    drawCursorItem->setRect(ringRect);
    drawCursorOutlineItem->setRect(ringRect);
    drawCursorItem->setPos(scenePos);
    drawCursorItem->show();
}

void QVGraphicsView::hideDrawCursor()
{
    if (drawCursorItem)
        drawCursorItem->hide();
}

QPen QVGraphicsView::makeDrawingPen() const
{
    const bool crispCorners = drawSettings.tool == DrawSettings::Tool::Rectangle;
    return QPen(drawSettings.color, drawSettings.width, Qt::SolidLine,
                crispCorners ? Qt::SquareCap : Qt::RoundCap,
                crispCorners ? Qt::MiterJoin : Qt::RoundJoin);
}

void QVGraphicsView::beginDrawing(const QPointF &scenePos)
{
    clearRedoDrawings();
    drawStartScenePos = scenePos;
    lastPenScenePos = scenePos;
    hasPenStrokeMoved = false;
    isDrawing = true;

    const QPen pen = makeDrawingPen();
    QGraphicsItem *item = nullptr;

    switch (drawSettings.tool) {
    case DrawSettings::Tool::Pen: {
        activePenPath = QPainterPath(scenePos);
        // Tiny segment so a single click leaves a dot (round caps)
        activePenPath.lineTo(scenePos + QPointF(clickDotSegment, 0.0));
        auto *pathItem = new QGraphicsPathItem(activePenPath);
        pathItem->setPen(pen);
        pathItem->setBrush(Qt::NoBrush);
        item = pathItem;
        break;
    }
    case DrawSettings::Tool::Line: {
        auto *lineItem = new QGraphicsLineItem(QLineF(scenePos, scenePos));
        lineItem->setPen(pen);
        item = lineItem;
        break;
    }
    case DrawSettings::Tool::Rectangle: {
        auto *rectItem = new QGraphicsRectItem(QRectF(scenePos, QSizeF(0, 0)));
        rectItem->setPen(pen);
        rectItem->setBrush(Qt::NoBrush);
        item = rectItem;
        break;
    }
    case DrawSettings::Tool::Ellipse: {
        auto *ellipseItem = new QGraphicsEllipseItem(QRectF(scenePos, QSizeF(0, 0)));
        ellipseItem->setPen(pen);
        ellipseItem->setBrush(Qt::NoBrush);
        item = ellipseItem;
        break;
    }
    }

    item->setZValue(drawingZValue);
    item->setAcceptedMouseButtons(Qt::NoButton);
    scene()->addItem(item);
    activeDrawingItem = item;
}

void QVGraphicsView::updateDrawing(const QPointF &scenePos, bool constrain)
{
    if (!isDrawing || !activeDrawingItem)
        return;

    const QPointF targetPos = constrain && drawSettings.tool != DrawSettings::Tool::Pen
            ? constrainedDrawingTarget(drawStartScenePos, scenePos, drawSettings.tool)
            : scenePos;

    switch (drawSettings.tool) {
    case DrawSettings::Tool::Pen: {
        const QPointF delta = targetPos - lastPenScenePos;
        if (std::hypot(delta.x(), delta.y()) < minPenPointDistance)
            break;

        if (!hasPenStrokeMoved) {
            // Replace the initial click-dot stub with a smooth curve from the true start
            activePenPath = QPainterPath(drawStartScenePos);
            activePenPath.lineTo((drawStartScenePos + targetPos) * 0.5);
            hasPenStrokeMoved = true;
        } else {
            const QPointF midPoint = (lastPenScenePos + targetPos) * 0.5;
            activePenPath.quadTo(lastPenScenePos, midPoint);
        }
        lastPenScenePos = targetPos;
        static_cast<QGraphicsPathItem *>(activeDrawingItem)->setPath(activePenPath);
        break;
    }
    case DrawSettings::Tool::Line:
        static_cast<QGraphicsLineItem *>(activeDrawingItem)
                ->setLine(QLineF(drawStartScenePos, targetPos));
        break;
    case DrawSettings::Tool::Rectangle:
        static_cast<QGraphicsRectItem *>(activeDrawingItem)
                ->setRect(QRectF(drawStartScenePos, targetPos).normalized());
        break;
    case DrawSettings::Tool::Ellipse:
        static_cast<QGraphicsEllipseItem *>(activeDrawingItem)
                ->setRect(QRectF(drawStartScenePos, targetPos).normalized());
        break;
    }
}

void QVGraphicsView::finishDrawing(const QPointF &scenePos, bool constrain)
{
    updateDrawing(scenePos, constrain);

    if (activeDrawingItem && drawSettings.tool == DrawSettings::Tool::Pen && hasPenStrokeMoved) {
        activePenPath.quadTo(lastPenScenePos, scenePos);
        static_cast<QGraphicsPathItem *>(activeDrawingItem)->setPath(activePenPath);
    }

    // Discard degenerate shapes (a plain click); pen clicks stay as dots
    const QPointF delta = scenePos - drawStartScenePos;
    const bool degenerate = qAbs(delta.x()) < degenerateDrawingThreshold
            && qAbs(delta.y()) < degenerateDrawingThreshold;

    if (activeDrawingItem && degenerate && drawSettings.tool != DrawSettings::Tool::Pen) {
        delete activeDrawingItem;
    } else if (activeDrawingItem) {
        drawingItems.append(activeDrawingItem);
        emit drawingCountChanged(drawingItems.size());
    }

    activeDrawingItem = nullptr;
    activePenPath = QPainterPath();
    hasPenStrokeMoved = false;
    isDrawing = false;
}

QPixmap QVGraphicsView::flattenDrawings() const
{
    QImage out = imageCore.getLoadedPixmap().toImage();
    if (out.isNull())
        return QPixmap();

    if (out.format() == QImage::Format_Indexed8 || out.format() == QImage::Format_Mono
        || out.format() == QImage::Format_MonoLSB) {
        out = out.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }

    // Render only the annotations on top of the already-copied base image
    const bool pixmapWasVisible = loadedPixmapItem->isVisible();
    const bool cursorWasVisible = drawCursorItem && drawCursorItem->isVisible();
    loadedPixmapItem->hide();
    cropDimItem->hide();
    cropSelectionItem->hide();
    if (drawCursorItem)
        drawCursorItem->hide();

    {
        QPainter painter(&out);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setClipRect(out.rect());
        scene()->render(&painter, QRectF(out.rect()), QRectF(out.rect()));
    }

    loadedPixmapItem->setVisible(pixmapWasVisible);
    if (drawCursorItem && cursorWasVisible)
        drawCursorItem->show();

    return QPixmap::fromImage(out);
}

void QVGraphicsView::clearDrawings()
{
    delete activeDrawingItem;
    activeDrawingItem = nullptr;
    activePenPath = QPainterPath();
    hasPenStrokeMoved = false;
    isDrawing = false;
    clearRedoDrawings();
    const bool hadItems = !drawingItems.isEmpty();
    qDeleteAll(drawingItems);
    drawingItems.clear();
    if (hadItems)
        emit drawingCountChanged(0);
}

void QVGraphicsView::resetEditState()
{
    if (!isEditing())
        return;

    clearEditBuffers();
    loadedPixmapItem->setScale(1.0);
    clearDrawings();
    hideDrawCursor();

    cropDragging = false;
    cropDragHandle = CropHandle::None;
    hasCropSelection = false;
    cropDimItem->hide();
    cropSelectionItem->hide();
    viewport()->setMouseTracking(false);

    editMode = EditMode::None;
    setRenderHint(QPainter::Antialiasing, false);
    setDragMode(QGraphicsView::ScrollHandDrag);
    viewport()->setCursor(Qt::ArrowCursor);

    emit editModeChanged(EditMode::None);
}

void QVGraphicsView::applyAdjustPreview()
{
    if (editMode != EditMode::Adjust || editPreviewImage.isNull())
        return;

    if (!hasPendingAdjustments()) {
        showPixmap(editBasePixmap);
        return;
    }

    const QPixmap preview = QPixmap::fromImage(
            QVImageCore::applyAdjustments(editPreviewImage, pendingBrightness, pendingContrast,
                                          pendingSaturation, pendingWarmth));
    const qreal scaleFactor = editBaseImage.width() >= editBaseImage.height()
            ? static_cast<qreal>(editBaseImage.width()) / qMax(1, preview.width())
            : static_cast<qreal>(editBaseImage.height()) / qMax(1, preview.height());
    loadedPixmapItem->setPixmap(preview);
    loadedPixmapItem->setScale(scaleFactor);
}

QVGraphicsView::CropHandles QVGraphicsView::cropHandleAt(const QPointF &scenePos) const
{
    if (!hasCropSelection)
        return CropHandle::None;

    // Grab tolerance is constant in screen pixels, so convert it to scene units
    const qreal scale = qMax(qAbs(transform().m11()), 0.0001);
    const qreal tolerance = cropHandleHitRadius / scale;

    const bool nearLeft = qAbs(scenePos.x() - cropRect.left()) <= tolerance;
    const bool nearRight = qAbs(scenePos.x() - cropRect.right()) <= tolerance;
    const bool nearTop = qAbs(scenePos.y() - cropRect.top()) <= tolerance;
    const bool nearBottom = qAbs(scenePos.y() - cropRect.bottom()) <= tolerance;

    const QRectF grabArea = cropRect.adjusted(-tolerance, -tolerance, tolerance, tolerance);
    if (!grabArea.contains(scenePos))
        return CropHandle::None;

    CropHandles handle = CropHandle::None;

    // Prefer the nearer edge when a tiny selection makes both candidates match
    if (nearLeft && nearRight) {
        handle |= (scenePos.x() - cropRect.left() < cropRect.right() - scenePos.x())
                ? CropHandle::Left
                : CropHandle::Right;
    } else if (nearLeft) {
        handle |= CropHandle::Left;
    } else if (nearRight) {
        handle |= CropHandle::Right;
    }

    if (nearTop && nearBottom) {
        handle |= (scenePos.y() - cropRect.top() < cropRect.bottom() - scenePos.y())
                ? CropHandle::Top
                : CropHandle::Bottom;
    } else if (nearTop) {
        handle |= CropHandle::Top;
    } else if (nearBottom) {
        handle |= CropHandle::Bottom;
    }

    if (handle != CropHandles(CropHandle::None))
        return handle;

    return cropRect.contains(scenePos) ? CropHandle::Move : CropHandle::None;
}

void QVGraphicsView::updateCropCursor(CropHandles handle)
{
    if (editMode != EditMode::Crop)
        return;

    // The view may be mirrored/flipped; swap sides so diagonal cursors match what is shown
    if (transform().m11() < 0 && (handle & (CropHandle::Left | CropHandle::Right)))
        handle ^= (CropHandle::Left | CropHandle::Right);
    if (transform().m22() < 0 && (handle & (CropHandle::Top | CropHandle::Bottom)))
        handle ^= (CropHandle::Top | CropHandle::Bottom);

    Qt::CursorShape shape = Qt::ArrowCursor;
    if (handle == CropHandles(CropHandle::Move)) {
        shape = cropDragging ? Qt::ClosedHandCursor : Qt::OpenHandCursor;
    } else if (handle == (CropHandle::Left | CropHandle::Top)
               || handle == (CropHandle::Right | CropHandle::Bottom)) {
        shape = Qt::SizeFDiagCursor;
    } else if (handle == (CropHandle::Right | CropHandle::Top)
               || handle == (CropHandle::Left | CropHandle::Bottom)) {
        shape = Qt::SizeBDiagCursor;
    } else if (handle == CropHandles(CropHandle::Left)
               || handle == CropHandles(CropHandle::Right)) {
        shape = Qt::SizeHorCursor;
    } else if (handle == CropHandles(CropHandle::Top)
               || handle == CropHandles(CropHandle::Bottom)) {
        shape = Qt::SizeVerCursor;
    }

    viewport()->setCursor(shape);
}

void QVGraphicsView::setCropAspectRatio(const QSizeF &aspect)
{
    if (editMode != EditMode::Crop || !hasCropSelection)
        return;

    cropAspectRatio = aspect;
    const qreal aspectRatio = effectiveCropAspectRatio(false);
    if (aspectRatio <= 0.0) {
        updateCropOverlay();
        return;
    }

    const QRectF bounds = loadedPixmapItem->boundingRect();
    if (bounds.isEmpty())
        return;

    // Fit the largest box of the requested ratio inside the current selection (or the full
    // bounds if the selection is tiny), centered on the current selection.
    const QRectF base = cropRect.width() >= minimumCropAspectBaseSize
                    && cropRect.height() >= minimumCropAspectBaseSize
            ? cropRect
            : bounds;

    qreal width = base.width();
    qreal height = qRound(width / aspectRatio);
    if (height > base.height()) {
        height = base.height();
        width = qRound(height * aspectRatio);
    }
    width = qBound(1.0, static_cast<qreal>(qRound(width)), bounds.width());
    height = qBound(1.0, static_cast<qreal>(qRound(height)), bounds.height());

    const QPointF center = cropRect.center();
    qreal left = qRound(center.x() - width / 2.0);
    qreal top = qRound(center.y() - height / 2.0);
    left = qBound(bounds.left(), left, bounds.right() - width);
    top = qBound(bounds.top(), top, bounds.bottom() - height);

    cropRect = QRectF(left, top, width, height);
    updateCropOverlay();
}

void QVGraphicsView::resetCropRect()
{
    if (editMode != EditMode::Crop)
        return;

    cropAspectRatio = freeCropAspectRatio;
    cropRect = loadedPixmapItem->boundingRect();
    hasCropSelection = true;
    updateCropOverlay();
}

qreal QVGraphicsView::effectiveCropAspectRatio(bool constrain) const
{
    if (cropAspectRatio.width() < 0.0 && cropAspectRatio.height() < 0.0) {
        const QSize imageSize = getLoadedPixmap().size();
        if (imageSize.width() > 0 && imageSize.height() > 0) {
            return static_cast<qreal>(imageSize.width()) / static_cast<qreal>(imageSize.height());
        }
        return 0.0;
    }

    if (cropAspectRatio.width() > 0.0 && cropAspectRatio.height() > 0.0)
        return cropAspectRatio.width() / cropAspectRatio.height();

    if (constrain)
        return 1.0; // Shift in Free mode constrains to a 1:1 square

    return 0.0;
}

void QVGraphicsView::dragCropTo(const QPointF &scenePos, bool constrain)
{
    if (!cropDragging || cropDragHandle == CropHandles(CropHandle::None))
        return;

    const QRectF bounds = loadedPixmapItem->boundingRect();
    // Whole image pixels only, so the overlay always matches the cropped result
    const qreal dx = qRound(scenePos.x() - cropDragStartScene.x());
    const qreal dy = qRound(scenePos.y() - cropDragStartScene.y());
    const qreal aspectRatio = effectiveCropAspectRatio(constrain);

    const bool horizontalHandle =
            cropDragHandle.testFlag(CropHandle::Left) || cropDragHandle.testFlag(CropHandle::Right);
    const bool verticalHandle =
            cropDragHandle.testFlag(CropHandle::Top) || cropDragHandle.testFlag(CropHandle::Bottom);

    QRectF rect = cropRectAtDragStart;
    if (cropDragHandle == CropHandles(CropHandle::Move)) {
        rect = dragCropMove(rect, bounds, dx, dy);
    } else if (aspectRatio <= 0.0) {
        rect = dragCropFree(rect, bounds, dx, dy);
    } else if (horizontalHandle && verticalHandle) {
        rect = dragCropCorner(rect, bounds, dx, dy, aspectRatio);
    } else if (horizontalHandle) {
        rect = dragCropHorizontalEdge(rect, bounds, dx, aspectRatio);
    } else if (verticalHandle) {
        rect = dragCropVerticalEdge(rect, bounds, dy, aspectRatio);
    }

    cropRect = rect;
    updateCropOverlay();
}

QRectF QVGraphicsView::dragCropMove(QRectF rect, const QRectF &bounds, qreal dx, qreal dy) const
{
    rect.translate(dx, dy);
    rect.moveLeft(qBound(bounds.left(), rect.left(), bounds.right() - rect.width()));
    rect.moveTop(qBound(bounds.top(), rect.top(), bounds.bottom() - rect.height()));
    return rect;
}

QRectF QVGraphicsView::dragCropFree(QRectF rect, const QRectF &bounds, qreal dx, qreal dy) const
{
    if (cropDragHandle.testFlag(CropHandle::Left))
        rect.setLeft(qBound(bounds.left(), rect.left() + dx, rect.right() - minimumCropSize));
    if (cropDragHandle.testFlag(CropHandle::Right))
        rect.setRight(qBound(rect.left() + minimumCropSize, rect.right() + dx, bounds.right()));
    if (cropDragHandle.testFlag(CropHandle::Top))
        rect.setTop(qBound(bounds.top(), rect.top() + dy, rect.bottom() - minimumCropSize));
    if (cropDragHandle.testFlag(CropHandle::Bottom))
        rect.setBottom(qBound(rect.top() + minimumCropSize, rect.bottom() + dy, bounds.bottom()));
    return rect;
}

QRectF QVGraphicsView::dragCropCorner(QRectF rect, const QRectF &bounds, qreal dx, qreal dy,
                                      qreal aspectRatio) const
{
    const bool dragLeft = cropDragHandle.testFlag(CropHandle::Left);
    const bool dragTop = cropDragHandle.testFlag(CropHandle::Top);

    // Anchor the opposite corner
    const qreal anchorX = dragLeft ? rect.right() : rect.left();
    const qreal anchorY = dragTop ? rect.bottom() : rect.top();
    const qreal maxWidth = dragLeft ? (anchorX - bounds.left()) : (bounds.right() - anchorX);
    const qreal maxHeight = dragTop ? (anchorY - bounds.top()) : (bounds.bottom() - anchorY);

    const qreal rawWidth = dragLeft ? (rect.width() - dx) : (rect.width() + dx);
    const qreal rawHeight = dragTop ? (rect.height() - dy) : (rect.height() + dy);

    qreal width = qMax(minimumCropSize, qMax(rawWidth, rawHeight * aspectRatio));
    qreal height = width / aspectRatio;
    if (width > maxWidth) {
        width = maxWidth;
        height = width / aspectRatio;
    }
    if (height > maxHeight) {
        height = maxHeight;
        width = height * aspectRatio;
    }
    width = qMax(minimumCropSize, static_cast<qreal>(qRound(width)));
    height = qMax(minimumCropSize, static_cast<qreal>(qRound(height)));

    const qreal left = dragLeft ? (anchorX - width) : anchorX;
    const qreal top = dragTop ? (anchorY - height) : anchorY;
    return QRectF(left, top, width, height);
}

QRectF QVGraphicsView::dragCropHorizontalEdge(QRectF rect, const QRectF &bounds, qreal dx,
                                              qreal aspectRatio) const
{
    const bool dragLeft = cropDragHandle.testFlag(CropHandle::Left);

    // Scale height symmetrically around the vertical center
    const qreal anchorX = dragLeft ? rect.right() : rect.left();
    const qreal centerY = rect.center().y();
    const qreal maxWidthByX = dragLeft ? (anchorX - bounds.left()) : (bounds.right() - anchorX);
    const qreal maxHeightByY = 2.0 * qMin(centerY - bounds.top(), bounds.bottom() - centerY);
    const qreal maxWidth = qMin(maxWidthByX, maxHeightByY * aspectRatio);

    const qreal rawWidth = dragLeft ? (rect.width() - dx) : (rect.width() + dx);
    const qreal width = qBound(minimumCropSize, static_cast<qreal>(qRound(rawWidth)),
                               qMax(minimumCropSize, static_cast<qreal>(qFloor(maxWidth))));
    const qreal height = qBound(minimumCropSize, static_cast<qreal>(qRound(width / aspectRatio)),
                                bounds.height());
    qreal top = qRound(centerY - height / 2.0);
    top = qBound(bounds.top(), top, bounds.bottom() - height);
    const qreal left = dragLeft ? (anchorX - width) : anchorX;
    return QRectF(left, top, width, height);
}

QRectF QVGraphicsView::dragCropVerticalEdge(QRectF rect, const QRectF &bounds, qreal dy,
                                            qreal aspectRatio) const
{
    const bool dragTop = cropDragHandle.testFlag(CropHandle::Top);

    // Scale width symmetrically around the horizontal center
    const qreal anchorY = dragTop ? rect.bottom() : rect.top();
    const qreal centerX = rect.center().x();
    const qreal maxHeightByY = dragTop ? (anchorY - bounds.top()) : (bounds.bottom() - anchorY);
    const qreal maxWidthByX = 2.0 * qMin(centerX - bounds.left(), bounds.right() - centerX);
    const qreal maxHeight = qMin(maxHeightByY, maxWidthByX / aspectRatio);

    const qreal rawHeight = dragTop ? (rect.height() - dy) : (rect.height() + dy);
    const qreal height = qBound(minimumCropSize, static_cast<qreal>(qRound(rawHeight)),
                                qMax(minimumCropSize, static_cast<qreal>(qFloor(maxHeight))));
    const qreal width = qBound(minimumCropSize, static_cast<qreal>(qRound(height * aspectRatio)),
                               bounds.width());
    qreal left = qRound(centerX - width / 2.0);
    left = qBound(bounds.left(), left, bounds.right() - width);
    const qreal top = dragTop ? (anchorY - height) : anchorY;
    return QRectF(left, top, width, height);
}

void QVGraphicsView::updateCropOverlay()
{
    cropSelectionItem->setRect(cropRect);
    cropOutlineItem->setRect(cropRect);

    // Show rule-of-thirds composition lines dynamically while dragging so the image stays clean
    // at rest
    QPainterPath gridPath;
    if (cropDragging && cropRect.width() >= cropGridMinimumSize
        && cropRect.height() >= cropGridMinimumSize) {
        const qreal x1 = cropRect.left() + cropRect.width() / 3.0;
        const qreal x2 = cropRect.left() + (cropRect.width() * 2.0) / 3.0;
        const qreal y1 = cropRect.top() + cropRect.height() / 3.0;
        const qreal y2 = cropRect.top() + (cropRect.height() * 2.0) / 3.0;

        gridPath.moveTo(x1, cropRect.top());
        gridPath.lineTo(x1, cropRect.bottom());
        gridPath.moveTo(x2, cropRect.top());
        gridPath.lineTo(x2, cropRect.bottom());
        gridPath.moveTo(cropRect.left(), y1);
        gridPath.lineTo(cropRect.right(), y1);
        gridPath.moveTo(cropRect.left(), y2);
        gridPath.lineTo(cropRect.right(), y2);
    }
    cropGridItem->setPath(gridPath);
    cropGridOutlineItem->setPath(gridPath);

    cropSelectionItem->show();
    updateCropDimOverlay(cropRect);

    // Corners and edge midpoints
    const QPointF center = cropRect.center();
    const std::array<QPointF, 8> points = {
        { cropRect.topLeft(), QPointF(center.x(), cropRect.top()), cropRect.topRight(),
          QPointF(cropRect.right(), center.y()), cropRect.bottomRight(),
          QPointF(center.x(), cropRect.bottom()), cropRect.bottomLeft(),
          QPointF(cropRect.left(), center.y()) }
    };

    const qreal scale = qMax(qAbs(transform().m11()), 0.0001);
    constexpr qreal minEdgeBarScreenSpan = 48.0;
    const bool showHorizontalEdgeBars = cropRect.width() * scale >= minEdgeBarScreenSpan;
    const bool showVerticalEdgeBars = cropRect.height() * scale >= minEdgeBarScreenSpan;

    for (std::size_t i = 0; i < points.size(); ++i) {
        cropHandleItems.at(i)->setPos(cropSelectionItem->mapFromScene(points.at(i)));
        if (i == 1 || i == 5)
            cropHandleItems.at(i)->setVisible(showHorizontalEdgeBars);
        else if (i == 3 || i == 7)
            cropHandleItems.at(i)->setVisible(showVerticalEdgeBars);
        else
            cropHandleItems.at(i)->setVisible(true);
    }

    emit cropRectChanged(cropPixelRect(), getLoadedPixmap().size());
}

void QVGraphicsView::updateCropDimOverlay(const QRectF &selection)
{
    QPainterPath path;
    path.setFillRule(Qt::OddEvenFill);
    path.addRect(loadedPixmapItem->boundingRect());
    path.addRect(selection);

    cropDimItem->setPath(path);
    cropDimItem->show();
}

QRect QVGraphicsView::cropPixelRect() const
{
    if (!hasCropSelection)
        return {};

    return QVImageCore::clampCropRect(cropRect.toAlignedRect(), getLoadedPixmap().size());
}
