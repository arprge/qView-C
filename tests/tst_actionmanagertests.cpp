#include <QtTest>

#include "mainwindow.h"
#include "qvapplication.h"
#include "qveditpanel.h"
#include "qvgraphicsview.h"
#include "qvimagecore.h"

#include <QAction>
#include <QApplication>
#include <QEvent>
#include <QImage>
#include <QMenu>
#include <QPushButton>
#include <QSignalSpy>
#include <QSlider>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QToolButton>

class ActionManagerTests : public QObject
{
    Q_OBJECT

public:
    ActionManagerTests();
    ~ActionManagerTests();

private slots:
    void testClonedActionsUntracked();
    void testEditActionsRegistered();
    void testAdjustmentsLut();
    void testAdjustmentsPremultiplied();
    void testAdjustmentsOpaque();
    void testAdjustmentsLargeImage();
    void testClampCropRect();
    void testEditPanelCropBehavior();
    void testEditPanelAdjustBehavior();
    void testEditPanelDrawBehavior();
    void testEditPanelCommitWorkflow();
    void testEditSessionAndWindowActionScope();

private:
    static QPushButton *findVisibleButton(QVEditPanel &panel, const QString &text);
    static QToolButton *findVisibleToolButton(QVEditPanel &panel, const QString &text);
    static QSlider *findSliderByToolTip(QVEditPanel &panel, const QString &text);
};

ActionManagerTests::ActionManagerTests() { }

ActionManagerTests::~ActionManagerTests() { }

QPushButton *ActionManagerTests::findVisibleButton(QVEditPanel &panel, const QString &text)
{
    const QList<QPushButton *> buttons = panel.findChildren<QPushButton *>();
    for (QPushButton *button : buttons) {
        if (button->text() == text && button->isVisible())
            return button;
    }
    return nullptr;
}

QToolButton *ActionManagerTests::findVisibleToolButton(QVEditPanel &panel, const QString &text)
{
    const QList<QToolButton *> buttons = panel.findChildren<QToolButton *>();
    for (QToolButton *button : buttons) {
        if (button->text() == text && button->isVisible())
            return button;
    }
    return nullptr;
}

QSlider *ActionManagerTests::findSliderByToolTip(QVEditPanel &panel, const QString &text)
{
    const QList<QSlider *> sliders = panel.findChildren<QSlider *>();
    for (QSlider *slider : sliders) {
        if (slider->toolTip().contains(text))
            return slider;
    }
    return nullptr;
}

void ActionManagerTests::testClonedActionsUntracked()
{
    // Get initial counts of certain actions
    int fullscreenCount = qvApp->getActionManager().getAllInstancesOfAction("fullscreen").length();
    int openCount = qvApp->getActionManager().getAllInstancesOfAction("open").length();
    qDebug() << fullscreenCount;

    // Have window clone actions
    MainWindow window;
    window.show();
    // Make sure they were cloned
    QVERIFY(qvApp->getActionManager().getAllInstancesOfAction("fullscreen").length()
            != fullscreenCount);
    QVERIFY(qvApp->getActionManager().getAllInstancesOfAction("open").length() != openCount);
    // Untrack them
    window.close();

    // Make sure the count has not changed from the initial
    QCOMPARE(qvApp->getActionManager().getAllInstancesOfAction("fullscreen").length(),
             fullscreenCount);
    QCOMPARE(qvApp->getActionManager().getAllInstancesOfAction("open").length(), openCount);
}

void ActionManagerTests::testEditActionsRegistered()
{
    const auto &actionManager = qvApp->getActionManager();

    const QAction *cropAction = actionManager.getAction("editcrop");
    const QAction *brightnessContrastAction = actionManager.getAction("brightnesscontrast");
    const QAction *drawAction = actionManager.getAction("draw");

    QVERIFY(cropAction);
    QVERIFY(brightnessContrastAction);
    QVERIFY(drawAction);

    const QString stillImageDisable = QStringLiteral("stillimagedisable");
    QCOMPARE(drawAction->data().toStringList().last(), stillImageDisable);
    QCOMPARE(cropAction->data().toStringList().last(), stillImageDisable);
    QCOMPARE(brightnessContrastAction->data().toStringList().last(), stillImageDisable);
    QVERIFY(!drawAction->isEnabled());
    QVERIFY(!cropAction->isEnabled());
    QVERIFY(!brightnessContrastAction->isEnabled());
}

void ActionManagerTests::testAdjustmentsLut()
{
    QImage image(2, 2, QImage::Format_ARGB32);
    image.setPixel(0, 0, qRgba(10, 20, 30, 40));
    image.setPixel(1, 0, qRgba(128, 128, 128, 255));
    image.setPixel(0, 1, qRgba(250, 250, 250, 128));
    image.setPixel(1, 1, qRgba(0, 0, 0, 0));

    const QImage unchanged = QVImageCore::applyAdjustments(image, 0, 0);
    QCOMPARE(unchanged.pixel(0, 0), image.pixel(0, 0));
    QCOMPARE(unchanged.pixel(1, 1), image.pixel(1, 1));

    const QImage brighter = QVImageCore::applyAdjustments(image, 100, 0);
    QVERIFY(qRed(brighter.pixel(0, 0)) > 10);
    QVERIFY(qGreen(brighter.pixel(0, 0)) > 20);
    QVERIFY(qBlue(brighter.pixel(0, 0)) > 30);
    QVERIFY(qRed(brighter.pixel(1, 0)) > 128);
    QCOMPARE(qRed(brighter.pixel(0, 1)), 255);
    QCOMPARE(qRed(brighter.pixel(1, 1)), 0);
    QCOMPARE(qAlpha(brighter.pixel(0, 0)), 40);

    const QImage darker = QVImageCore::applyAdjustments(image, -100, 0);
    QVERIFY(qRed(darker.pixel(0, 0)) < 10);
    QCOMPARE(qRed(darker.pixel(1, 1)), 0);
    QVERIFY(qRed(darker.pixel(1, 0)) < 128);
    QVERIFY(qRed(darker.pixel(0, 1)) < 250);
    QCOMPARE(qAlpha(darker.pixel(0, 0)), 40);

    const QImage contrasted = QVImageCore::applyAdjustments(image, 0, 50);
    QCOMPARE(qRed(contrasted.pixel(1, 0)), 128);
    QVERIFY(qRed(contrasted.pixel(0, 1)) > 250);
    QCOMPARE(qAlpha(contrasted.pixel(0, 0)), 40);

    // Saturation: -100 desaturates to grayscale (R == G == B), +100 boosts chroma
    const QImage gray = QVImageCore::applyAdjustments(image, 0, 0, -100, 0);
    QCOMPARE(qRed(gray.pixel(0, 0)), qGreen(gray.pixel(0, 0)));
    QCOMPARE(qGreen(gray.pixel(0, 0)), qBlue(gray.pixel(0, 0)));
    QCOMPARE(qAlpha(gray.pixel(0, 0)), 40);

    // Warmth: positive warmth boosts red, lowers blue, and preserves pure black
    const QImage warm = QVImageCore::applyAdjustments(image, 0, 0, 0, 50);
    QVERIFY(qRed(warm.pixel(1, 0)) > 128);
    QVERIFY(qBlue(warm.pixel(1, 0)) < 128);
    QCOMPARE(qRed(warm.pixel(1, 1)), 0);
}

void ActionManagerTests::testAdjustmentsPremultiplied()
{
    QImage image(1, 1, QImage::Format_ARGB32_Premultiplied);
    image.setPixel(0, 0, qPremultiply(qRgba(100, 100, 100, 128)));

    const QImage result = QVImageCore::applyAdjustments(image, 20, 0);
    QCOMPARE(result.format(), QImage::Format_ARGB32_Premultiplied);
    const QRgb pixel = qUnpremultiply(result.pixel(0, 0));
    QVERIFY(qRed(pixel) > 100);
    QCOMPARE(qAlpha(pixel), 128);
}

void ActionManagerTests::testAdjustmentsOpaque()
{
    QImage image(1, 1, QImage::Format_RGB32);
    image.setPixel(0, 0, qRgb(60, 128, 200));

    const QImage result = QVImageCore::applyAdjustments(image, 0, 100);
    QCOMPARE(qAlpha(result.pixel(0, 0)), 255);
    QVERIFY(qRed(result.pixel(0, 0)) < 60);
    QCOMPARE(qGreen(result.pixel(0, 0)), 128);
    QVERIFY(qBlue(result.pixel(0, 0)) > 200);
}

void ActionManagerTests::testAdjustmentsLargeImage()
{
    // Large enough to take the multithreaded path
    QImage image(1500, 1000, QImage::Format_ARGB32);
    image.fill(qRgba(100, 100, 100, 200));
    image.setPixel(1499, 999, qRgba(0, 0, 0, 10));

    const QImage singleThreadRef = QVImageCore::applyAdjustments(image.copy(0, 0, 2, 2), 50, 0);
    const int expectedMid = qRed(singleThreadRef.pixel(0, 0));

    const QImage result = QVImageCore::applyAdjustments(image, 50, 0);
    QVERIFY(expectedMid > 100 && expectedMid < 200);
    QCOMPARE(qRed(result.pixel(0, 0)), expectedMid);
    QCOMPARE(qAlpha(result.pixel(0, 0)), 200);
    QCOMPARE(qRed(result.pixel(750, 500)), expectedMid);
    QCOMPARE(qAlpha(result.pixel(1499, 999)), 10);
}

void ActionManagerTests::testClampCropRect()
{
    const QSize size(100, 50);
    QCOMPARE(QVImageCore::clampCropRect(QRect(10, 10, 20, 20), size), QRect(10, 10, 20, 20));
    QCOMPARE(QVImageCore::clampCropRect(QRect(-10, -10, 30, 30), size), QRect(0, 0, 20, 20));
    QCOMPARE(QVImageCore::clampCropRect(QRect(90, 40, 50, 50), size), QRect(90, 40, 10, 10));
    QVERIFY(QVImageCore::clampCropRect(QRect(200, 200, 10, 10), size).isEmpty());
    QVERIFY(QVImageCore::clampCropRect(QRect(), size).isEmpty());
}

void ActionManagerTests::testEditPanelCropBehavior()
{
    QVEditPanel panel;
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));

    // Palette and font changes should safely refresh icons and readouts
    QEvent paletteEvent(QEvent::PaletteChange);
    QApplication::sendEvent(&panel, &paletteEvent);
    QEvent fontEvent(QEvent::FontChange);
    QApplication::sendEvent(&panel, &fontEvent);

    // Crop mode: live dimensions readout, aspect ratio presets, and Reset button state
    panel.setMode(QVGraphicsView::EditMode::Crop);

    panel.setCropDimensions(QRect(0, 0, 1920, 1080), QSize(1920, 1080));
    QPushButton *cropResetButton = findVisibleButton(panel, QStringLiteral("Reset"));
    QVERIFY(cropResetButton);
    QVERIFY(!cropResetButton->isEnabled());

    panel.setCropDimensions(QRect(100, 100, 800, 600), QSize(1920, 1080));
    QVERIFY(cropResetButton->isEnabled());

    QToolButton *originalPreset = findVisibleToolButton(panel, QStringLiteral("Original"));
    QVERIFY(originalPreset);
    panel.setCropDimensions(QRect(0, 0, 1920, 1080), QSize(1920, 1080));
    QVERIFY(!cropResetButton->isEnabled());
    originalPreset->click();
    QVERIFY(cropResetButton->isEnabled());

    QToolButton *squarePreset = findVisibleToolButton(panel, QStringLiteral("1:1"));
    QVERIFY(squarePreset);

    QSignalSpy ratioSpy(&panel, &QVEditPanel::cropAspectRatioChanged);
    squarePreset->click();
    QCOMPARE(ratioSpy.count(), 1);
    QCOMPARE(ratioSpy.at(0).at(0).toSizeF(), QSizeF(1, 1));

    // Clicking a non-square preset again flips between landscape and portrait (16:9 <-> 9:16)
    QToolButton *widePreset = findVisibleToolButton(panel, QStringLiteral("16:9"));
    QVERIFY(widePreset);
    widePreset->click();
    QCOMPARE(ratioSpy.count(), 2);
    QCOMPARE(ratioSpy.at(1).at(0).toSizeF(), QSizeF(16, 9));
    widePreset->click();
    QCOMPARE(ratioSpy.count(), 3);
    QCOMPARE(ratioSpy.at(2).at(0).toSizeF(), QSizeF(9, 16));
    QCOMPARE(widePreset->text(), QStringLiteral("9:16"));

    QSignalSpy resetCropSpy(&panel, &QVEditPanel::resetCropRequested);
    cropResetButton->click();
    QCOMPARE(resetCropSpy.count(), 1);
    QCOMPARE(widePreset->text(), QStringLiteral("16:9"));
}

void ActionManagerTests::testEditPanelAdjustBehavior()
{
    QVEditPanel panel;
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));

    // Adjust mode: Reset and Compare start disabled; modifying a slider enables them
    panel.setMode(QVGraphicsView::EditMode::Adjust);
    QCOMPARE(panel.brightness(), 0);
    QCOMPARE(panel.contrast(), 0);
    QCOMPARE(panel.saturation(), 0);
    QCOMPARE(panel.warmth(), 0);

    QPushButton *compareButton = findVisibleButton(panel, QStringLiteral("Compare"));
    QPushButton *resetButton = findVisibleButton(panel, QStringLiteral("Reset"));
    QVERIFY(compareButton && resetButton);
    QVERIFY(!compareButton->isEnabled());
    QVERIFY(!resetButton->isEnabled());

    QSlider *brightnessSlider = findSliderByToolTip(panel, QStringLiteral("Brightness"));
    QVERIFY(brightnessSlider);

    QSignalSpy adjustSpy(&panel, &QVEditPanel::adjustmentsChanged);
    brightnessSlider->setValue(40);
    QCOMPARE(panel.brightness(), 40);
    QVERIFY(compareButton->isEnabled());
    QVERIFY(resetButton->isEnabled());
    QCOMPARE(adjustSpy.count(), 1);

    // Press & hold Compare emits compareOriginalChanged(true/false)
    QSignalSpy compareSpy(&panel, &QVEditPanel::compareOriginalChanged);
    QTest::mousePress(compareButton, Qt::LeftButton);
    QTest::mouseRelease(compareButton, Qt::LeftButton);
    QCOMPARE(compareSpy.count(), 2);
    QCOMPARE(compareSpy.at(0).at(0).toBool(), true);
    QCOMPARE(compareSpy.at(1).at(0).toBool(), false);

    // Clicking Reset resets all sliders to 0 and disables Compare & Reset
    resetButton->click();
    QCOMPARE(panel.brightness(), 0);
    QVERIFY(!compareButton->isEnabled());
    QVERIFY(!resetButton->isEnabled());

    // Clicking on left side of track jumps directly toward negative values
    QTest::mousePress(brightnessSlider, Qt::LeftButton, Qt::NoModifier,
                      QPoint(10, brightnessSlider->height() / 2));
    QTest::mouseRelease(brightnessSlider, Qt::LeftButton, Qt::NoModifier,
                        QPoint(10, brightnessSlider->height() / 2));
    QVERIFY(panel.brightness() < -50);

    // Double-click on an Adjust slider resets it back to 0
    brightnessSlider->setValue(65);
    QCOMPARE(panel.brightness(), 65);
    QTest::mouseDClick(brightnessSlider, Qt::LeftButton, Qt::NoModifier,
                       brightnessSlider->rect().center());
    QCOMPARE(panel.brightness(), 0);
}

void ActionManagerTests::testEditPanelDrawBehavior()
{
    QVEditPanel panel;
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));

    // Draw mode: Undo and Clear track drawing history count
    panel.setMode(QVGraphicsView::EditMode::Draw);
    QPushButton *undoButton = findVisibleButton(panel, QStringLiteral("Undo"));
    QPushButton *clearButton = findVisibleButton(panel, QStringLiteral("Clear"));
    QVERIFY(undoButton && clearButton);
    QVERIFY(!undoButton->isEnabled());
    QVERIFY(!clearButton->isEnabled());

    panel.setDrawHistoryCount(2);
    QVERIFY(undoButton->isEnabled());
    QVERIFY(clearButton->isEnabled());

    QSignalSpy clearSpy(&panel, &QVEditPanel::clearDrawingsRequested);
    clearButton->click();
    QCOMPARE(clearSpy.count(), 1);

    panel.setDrawHistoryCount(0);
    QVERIFY(!undoButton->isEnabled());
    QVERIFY(!clearButton->isEnabled());

    // Switching tool updates DrawSettings
    QToolButton *rectangleButton = findVisibleToolButton(panel, QStringLiteral("Rectangle"));
    QVERIFY(rectangleButton);
    QCOMPARE(rectangleButton->toolButtonStyle(), Qt::ToolButtonIconOnly);

    QSignalSpy drawSpy(&panel, &QVEditPanel::drawSettingsChanged);
    rectangleButton->click();
    QCOMPARE(panel.drawSettings().tool, QVGraphicsView::DrawSettings::Tool::Rectangle);
    QCOMPARE(drawSpy.count(), 1);

    // Resolution-aware default stroke width scales with image size before user customization
    panel.setImageSize(QSize(3840, 2160));
    QCOMPARE(panel.drawSettings().width, 9);
    panel.setImageSize(QSize(400, 300));
    QCOMPARE(panel.drawSettings().width, 2);

    // Stroke width slider should allow 3 and 5 without snapping to default 4
    QSlider *widthSlider = findSliderByToolTip(panel, QStringLiteral("Stroke width"));
    QVERIFY(widthSlider);
    widthSlider->setValue(3);
    QCOMPARE(panel.drawSettings().width, 3);
    QCOMPARE(widthSlider->value(), 3);
    widthSlider->setValue(5);
    QCOMPARE(panel.drawSettings().width, 5);
    QCOMPARE(widthSlider->value(), 5);

    // Manual width survives subsequent image-size updates and steps cleanly via stepDrawWidth
    panel.setImageSize(QSize(3840, 2160));
    QCOMPARE(panel.drawSettings().width, 5);
    panel.stepDrawWidth(5);
    QCOMPARE(panel.drawSettings().width, 10);
    panel.stepDrawWidth(-200);
    QCOMPARE(panel.drawSettings().width, 1);
    panel.stepDrawWidth(200);
    QCOMPARE(panel.drawSettings().width, 100);

    // At normal desktop width, Draw panel hugs its single-row height (shorter than 2-row Adjust)
    panel.resize(900, 40);
    QApplication::processEvents();
    const int drawHeight = panel.sizeHint().height();
    panel.setMode(QVGraphicsView::EditMode::Adjust);
    const int adjustHeight = panel.sizeHint().height();
    panel.setMode(QVGraphicsView::EditMode::Draw);
    QVERIFY2(drawHeight < adjustHeight,
             qPrintable(QString("Draw panel height (%1) should be shorter than Adjust (%2)")
                                .arg(drawHeight)
                                .arg(adjustHeight)));
    QVERIFY2(drawHeight < 52,
             qPrintable(QString("Single-row Draw panel too tall: %1").arg(drawHeight)));

    // Narrow tiling WM width wraps cleanly to a compact two-row layout without cramping
    panel.resize(540, panel.sizeHint().height());
    QApplication::processEvents();
    QVERIFY2(panel.minimumSizeHint().width() <= 500,
             qPrintable(QString("Compact Draw panel too wide: %1")
                                .arg(panel.minimumSizeHint().width())));
    QVERIFY2(panel.sizeHint().height() > drawHeight,
             qPrintable(QString("Compact Draw panel should wrap to two rows (got %1 vs %2)")
                                .arg(panel.sizeHint().height())
                                .arg(drawHeight)));
}

void ActionManagerTests::testEditPanelCommitWorkflow()
{
    QVEditPanel panel;
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));

    QToolButton *cancelButton = findVisibleToolButton(panel, QStringLiteral("Cancel"));
    QToolButton *saveButton = findVisibleToolButton(panel, QStringLiteral("Save Copy…"));
    QVERIFY(cancelButton && saveButton);
    QVERIFY(cancelButton->autoRaise());
    QCOMPARE(saveButton->popupMode(), QToolButton::MenuButtonPopup);

    // Commit buttons must rely on native QStyle/QPalette rather than QSS overrides
    QVERIFY(cancelButton->styleSheet().isEmpty());
    QVERIFY(saveButton->styleSheet().isEmpty());

    QMenu *saveMenu = saveButton->menu();
    QVERIFY(saveMenu);
    QCOMPARE(saveMenu->actions().size(), 2);
    QAction *saveCopyAction = saveMenu->actions().at(0);
    QAction *replaceOriginalAction = saveMenu->actions().at(1);
    QVERIFY(saveCopyAction->text().contains(QStringLiteral("Save Copy")));
    QVERIFY(replaceOriginalAction->text().contains(QStringLiteral("Replace Original")));

    const QString saveShortcut = QKeySequence(Qt::Key_Return).toString(QKeySequence::NativeText);
    const QString replaceShortcut =
            QKeySequence(Qt::CTRL | Qt::Key_Return).toString(QKeySequence::NativeText);

    // Crop mode: Save starts disabled until crop rect is modified
    panel.setMode(QVGraphicsView::EditMode::Crop);
    QVERIFY(cancelButton->isVisible() && cancelButton->isEnabled());
    QVERIFY(saveButton->isVisible() && !saveButton->isEnabled());
    QVERIFY(!panel.hasChanges());
    const QString disabledTooltip = saveButton->toolTip();
    QVERIFY(disabledTooltip.contains(saveShortcut));
    QVERIFY(disabledTooltip.contains(replaceShortcut));

    panel.setCropDimensions(QRect(0, 0, 800, 600), QSize(800, 600));
    QVERIFY(!saveButton->isEnabled());

    panel.setCropDimensions(QRect(50, 50, 400, 300), QSize(800, 600));
    QVERIFY(saveButton->isEnabled());
    QVERIFY(panel.hasChanges());
    const QString enabledTooltip = saveButton->toolTip();
    QVERIFY(enabledTooltip != disabledTooltip);
    QVERIFY(enabledTooltip.contains(saveShortcut));
    QVERIFY(enabledTooltip.contains(replaceShortcut));

    // Primary Save Copy… click emits SaveCopy
    QSignalSpy commitSpy(&panel, &QVEditPanel::commitRequested);
    saveButton->click();
    QCOMPARE(commitSpy.count(), 1);
    QCOMPARE(commitSpy.at(0).at(0).value<QVGraphicsView::CommitAction>(),
             QVGraphicsView::CommitAction::SaveCopy);

    // Menu actions emit SaveCopy and ReplaceOriginal respectively
    saveCopyAction->trigger();
    QCOMPARE(commitSpy.count(), 2);
    QCOMPARE(commitSpy.at(1).at(0).value<QVGraphicsView::CommitAction>(),
             QVGraphicsView::CommitAction::SaveCopy);

    replaceOriginalAction->trigger();
    QCOMPARE(commitSpy.count(), 3);
    QCOMPARE(commitSpy.at(2).at(0).value<QVGraphicsView::CommitAction>(),
             QVGraphicsView::CommitAction::ReplaceOriginal);

    // Cancel click emits cancelRequested
    QSignalSpy cancelSpy(&panel, &QVEditPanel::cancelRequested);
    cancelButton->click();
    QCOMPARE(cancelSpy.count(), 1);

    // Adjust mode: Save tracks slider dirty state
    panel.setMode(QVGraphicsView::EditMode::Adjust);
    QVERIFY(cancelButton->isVisible() && cancelButton->isEnabled());
    QVERIFY(saveButton->isVisible() && !saveButton->isEnabled());

    QSlider *contrastSlider = findSliderByToolTip(panel, QStringLiteral("Contrast"));
    QVERIFY(contrastSlider);
    contrastSlider->setValue(25);
    QVERIFY(saveButton->isEnabled());
    contrastSlider->setValue(0);
    QVERIFY(!saveButton->isEnabled());

    // Draw mode: Save tracks drawing history count
    panel.setMode(QVGraphicsView::EditMode::Draw);
    QVERIFY(cancelButton->isVisible() && cancelButton->isEnabled());
    QVERIFY(saveButton->isVisible() && !saveButton->isEnabled());

    panel.setDrawHistoryCount(1);
    QVERIFY(saveButton->isEnabled());
    panel.setDrawHistoryCount(0);
    QVERIFY(!saveButton->isEnabled());
}

void ActionManagerTests::testEditSessionAndWindowActionScope()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString imagePath = tempDir.filePath(QStringLiteral("sample.png"));

    QImage source(64, 48, QImage::Format_ARGB32);
    source.fill(QColor(80, 120, 160));
    QVERIFY(source.save(imagePath, "PNG"));

    MainWindow windowA;
    MainWindow windowB;
    windowA.openFile(imagePath);
    windowB.openFile(imagePath);

    QVERIFY(QTest::qWaitFor(
            [&]() { return windowA.getIsPixmapLoaded() && windowB.getIsPixmapLoaded(); }));

    const auto getRotateRightAction = [](MainWindow &window) -> QAction * {
        const auto clones = qvApp->getActionManager().getAllClonesOfAction(
                QStringLiteral("rotateright"), &window);
        return clones.isEmpty() ? nullptr : clones.first();
    };

    QAction *rotateA = getRotateRightAction(windowA);
    QAction *rotateB = getRotateRightAction(windowB);
    QVERIFY(rotateA && rotateB);
    QVERIFY(rotateA->isEnabled());
    QVERIFY(rotateB->isEnabled());

    // Entering edit mode in windowA must disable rotate only in windowA
    windowA.crop();
    QVERIFY(!rotateA->isEnabled());
    QVERIFY(rotateB->isEnabled());

    auto *viewA = windowA.findChild<QVGraphicsView *>();
    QVERIFY(viewA);
    QVERIFY(viewA->isEditing());
    // Unmodified crop returns null (nothing to commit)
    QVERIFY(viewA->renderEditedPixmap().isNull());

    // Switching to 1:1 aspect changes 64x48 to 48x48 and produces a valid edited pixmap
    viewA->setCropAspectRatio(QSizeF(1, 1));
    const QPixmap edited = viewA->renderEditedPixmap();
    QVERIFY(!edited.isNull());
    QCOMPARE(edited.size(), QSize(48, 48));

    // Cancelling restores edit mode cleanly without modifying the loaded image
    viewA->cancelEdit();
    QVERIFY(!viewA->isEditing());
    QCOMPARE(viewA->getLoadedPixmap().size(), QSize(64, 48));
    QVERIFY(rotateA->isEnabled());

    // Saving via savePixmapToFile succeeds and round-trips dimensions
    const QString copyPath = tempDir.filePath(QStringLiteral("sample-edited.png"));
    QString errorString;
    QVERIFY2(QVImageCore::savePixmapToFile(edited, copyPath, &errorString),
             qPrintable(errorString));
    QCOMPARE(QImage(copyPath).size(), QSize(48, 48));
}

int main(int argc, char *argv[])
{
    QVApplication app(argc, argv);
    ActionManagerTests actionManagerTests;
    return QTest::qExec(&actionManagerTests, argc, argv);
}

#include "tst_actionmanagertests.moc"
