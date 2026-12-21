/* TAStudio's inline numeric editor for analog/mouse cells (owner, 2026-12-16,
 * issue 849): single-clicking an analog cell picks it (drag-painting, Up/Down
 * nudging and analog hotkeys still work); double-clicking opens a text field
 * over the cell itself in both upright and rotated rolls with no separate bar
 * along the bottom. Enter / Numpad Enter saves and closes (clamped to the
 * axis's range) without triggering bound hotkeys while typing, clicking outside
 * saves before acting on the click, and Escape cancels without saving; clicking
 * a button cell, frame number, empty space, or pressing Escape unpicks the cell. */
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPalette>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>

#include "chimera/engine.h"
#include "chimera/vm/branches_vm.hpp"
#include "chimera/vm/customize_vm.hpp"
#include "chimera/vm/host_input_vm.hpp"
#include "chimera/vm/hotkeys_vm.hpp"
#include "chimera/vm/input_log.hpp"
#include "chimera/vm/piano_roll_vm.hpp"
#include "chimera/vm/session_vm.hpp"
#include "../clipboard_relay.hpp"
#include "../file_places.hpp"
#include "../key_filter.hpp"
#include "../key_names.hpp"
#include "../piano_roll_item.hpp"
#include "../picture_item.hpp"
#include "../portal_file_chooser.hpp"
#include "../qml_view_model.hpp"

namespace fs = std::filesystem;
using namespace chimera;

namespace {

int failures = 0, checks = 0;
#define CHECK(c) \
	do { \
		checks++; \
		if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } \
	} while (0)

class QtDispatcher : public vm::Dispatcher
{
public:
	explicit QtDispatcher(QObject *context) : context_(context) {}
	void post(std::function<void()> fn) override { QMetaObject::invokeMethod(context_, std::move(fn), Qt::QueuedConnection); }

private:
	QObject *context_;
};

template <typename Pred> bool waitUntil(Pred &&pred, int ms = 4000)
{
	return QTest::qWaitFor(std::forward<Pred>(pred), ms);
}

int64_t dialOf(vm::PianoRollViewModel &roll, int64_t frame, int col)
{
	int64_t v = -9999;
	vm::fromValue(roll.frames().cell(frame, col), v);
	return v;
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	if (argc < 4)
	{
		std::fprintf(stderr, "usage: test-roll-analog-edit <synth-unplugged package> <rom> <work folder>\n");
		return 2;
	}
	const fs::path pkg = fs::absolute(argv[1]), rom = fs::absolute(argv[2]), work = fs::absolute(argv[3]);
	std::error_code ec;
	fs::remove_all(work, ec);
	fs::create_directories(work);

	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	qmlRegisterType<qt::PictureItem>("Chimera", 1, 0, "PictureItem");
	qmlRegisterType<qt::PianoRollItem>("Chimera", 1, 0, "PianoRollItem");

	QtDispatcher d(&app);
	vm::InputLog inputs;
	vm::SessionViewModel session(d, inputs);
	vm::PianoRollViewModel pianoRoll(d, inputs, session);
	vm::BranchesViewModel branches(d, inputs, session, pianoRoll);
	vm::CustomizeViewModel customize(d, session);
	vm::HotkeysViewModel hotkeys(d);
	vm::HostInputViewModel hostInput(d, session);
	qt::ClipboardRelay clipboard;

	int digitHotkeyHits = 0;
	hotkeys.add("TAStudio", "Save Branch 4", "4", [&](bool down) {
		if (down) digitHotkeyHits++;
	});
	hotkeys.add("TAStudio", "Save Branch 2", "2", [&](bool down) {
		if (down) digitHotkeyHits++;
	});

	/* build a minimal project beside the ROM and open synth_unplugged (which declares P1 Dial in [-100, 100]) */
	const fs::path gameDir = work / "game";
	fs::create_directories(gameDir);
	const fs::path beside = gameDir / rom.filename();
	fs::copy_file(rom, beside, fs::copy_options::overwrite_existing);
	const fs::path project = gameDir / "gridWalker.chimeraProject";
	{
		const char *perr = nullptr;
		ce_package *pk = ce_package_open(pkg.string().c_str(), &perr);
		CHECK(pk != nullptr);
		if (pk == nullptr) return 1;
		uint64_t len = 0;
		QJsonObject cfg;
		if (const uint8_t *raw = ce_package_entry(pk, "waterbox.config", &len))
			cfg = QJsonDocument::fromJson(QByteArray(reinterpret_cast<const char *>(raw), static_cast<int>(len))).object();
		const std::string sha = ce_package_sha1(pk) != nullptr ? ce_package_sha1(pk) : "";
		const QString coreName = cfg.value(QStringLiteral("coreName")).toString(QStringLiteral("Synth Unplugged"));
		const QString version = cfg.value(QStringLiteral("version")).toString();
		ce_project *p = ce_project_new();
		ce_project_set_core(p, coreName.toUtf8().constData(), version.toUtf8().constData(), sha.c_str());
		ce_project_file_add(p, beside.filename().string().c_str(), "rom", beside.string().c_str(), &perr);
		ce_project_set_settings_text(p, "{}", &perr);
		ce_project_set_title(p, "gridWalker");
		CHECK(ce_project_save(p, project.string().c_str(), &perr) == 0);
		ce_project_free(p);
		ce_package_free(pk);
	}
	std::string error;
	CHECK(session.run("openProject", {project.string(), pkg.string()}, error).has_value());
	CHECK(waitUntil([&] { return session.isOpen.get(); }, 10000));
	CHECK(session.axes().size() >= 1 && session.axes()[0].min == -100 && session.axes()[0].max == 100);
	CHECK(waitUntil([&] { return !pianoRoll.frames().columnName(0).empty(); }, 2000));
	pianoRoll.run("insertFrames", {int64_t{0}, int64_t{8}}, error);
	CHECK(waitUntil([&] { return pianoRoll.frameCount.get() >= 8; }));

	/* find column index of P1 Dial; bind P1 Up/P1 Dial if unbound filtering hid them */
	auto findDial = [&] {
		vm::RowModel &rows = pianoRoll.frames();
		for (int32_t c = 0; c < rows.columnCount(); c++)
			if (rows.columnIsNumber(c)) return c;
		return int32_t{-1};
	};
	int dialCol = findDial();
	CHECK(dialCol >= 1);
	if (dialCol < 1) return 1;

	qt::KeyFilter keyFilter(session, hotkeys, hostInput);
	app.installEventFilter(&keyFilter);

	qt::PortalFileChooser portalChooser;
	qt::FilePlaces filePlaces;
	qt::KeyNamer keyNamer;
	qt::QmlViewModel sessionQml(session), rollQml(pianoRoll), branchesQml(branches), customizeQml(customize);

	QQmlApplicationEngine engine;
	engine.rootContext()->setContextProperty(QStringLiteral("portalChooser"), &portalChooser);
	engine.rootContext()->setContextProperty(QStringLiteral("filePlaces"), &filePlaces);
	engine.rootContext()->setContextProperty(QStringLiteral("sessionCtx"), &sessionQml);
	engine.rootContext()->setContextProperty(QStringLiteral("rollCtx"), &rollQml);
	engine.rootContext()->setContextProperty(QStringLiteral("branchesCtx"), &branchesQml);
	engine.rootContext()->setContextProperty(QStringLiteral("customizeCtx"), &customizeQml);
	engine.rootContext()->setContextProperty(QStringLiteral("clipCtx"), &clipboard);
	engine.rootContext()->setContextProperty(QStringLiteral("keyNamerCtx"), &keyNamer);
	engine.loadData(R"(
		import QtQuick
		import QtQuick.Controls
		import "qrc:/chimera"
		ApplicationWindow {
			id: main
			width: 320; height: 240; visible: true
			property Component keyedItem: Component { MenuItem {} }
			property var folderOf: (k) => ""
			TAStudio {
				id: tas
				objectName: "tastudioWin"
				session: sessionCtx
				pianoRoll: rollCtx
				branches: branchesCtx
				clipboard: clipCtx
				customize: customizeCtx
				keyedItem: main.keyedItem
				folderOf: main.folderOf
				mainWindow: main
				keyNamer: keyNamerCtx
				visible: true
			}
		}
	)");
	auto *mainWin = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(mainWin != nullptr);
	if (mainWin == nullptr) return 1;
	auto *tasWin = mainWin->findChild<QQuickWindow *>(QStringLiteral("tastudioWin"));
	CHECK(tasWin != nullptr);
	if (tasWin == nullptr) return 1;
	tasWin->resize(900, 600);
	CHECK(QTest::qWaitForWindowExposed(tasWin));
	tasWin->requestActivate();
	QTest::qWait(80);

	auto findItem = [&](const QString &name) -> QQuickItem * {
		std::function<QQuickItem *(QQuickItem *)> walk = [&](QQuickItem *item) -> QQuickItem * {
			if (!item) return nullptr;
			if (item->objectName() == name) return item;
			for (QQuickItem *child : item->childItems())
				if (QQuickItem *found = walk(child)) return found;
			return nullptr;
		};
		return walk(tasWin->contentItem());
	};
	qt::PianoRollItem *roll = nullptr;
	QQuickItem *editorBox = nullptr, *editorInput = nullptr;
	waitUntil([&] {
		roll = qobject_cast<qt::PianoRollItem *>(findItem(QStringLiteral("pianoRoll")));
		editorBox = findItem(QStringLiteral("axisInlineEditor"));
		editorInput = findItem(QStringLiteral("axisInlineInput"));
		return roll != nullptr && editorBox != nullptr && editorInput != nullptr;
	});
	CHECK(roll != nullptr && editorBox != nullptr && editorInput != nullptr);
	CHECK(findItem(QStringLiteral("axisBar")) == nullptr);
	if (!roll || !editorBox || !editorInput)
	{
		std::fprintf(stderr, "rollCount=%lld roll=%p box=%p input=%p\n",
			static_cast<long long>(pianoRoll.rollCount.get()), static_cast<void *>(roll),
			static_cast<void *>(editorBox), static_cast<void *>(editorInput));
		return 1;
	}

	/* Helper to compute window-relative center of a shown cell */
	auto cellCenter = [&](qint64 r, int c) -> QPoint {
		const QRectF rect = roll->cellRect(r, c);
		return roll->mapToScene(rect.center()).toPoint();
	};
	/* Helper to ensure cell (r, dialCol) is horizontally scrolled into view if needed */
	if (roll->cellRect(2, dialCol).isEmpty()) roll->setScrollX(roll->scrollMax());
	const QRectF r2 = roll->cellRect(2, dialCol);
	CHECK(!r2.isEmpty());

	/* 1. Single-click picks analog cell without opening inline editor; Up/Down nudges */
	QTest::mouseClick(tasWin, Qt::LeftButton, Qt::NoModifier, cellCenter(2, dialCol));
	CHECK(waitUntil([&] { return pianoRoll.pickedFrame.get() == 2 && pianoRoll.pickedColumn.get() == dialCol; }));
	CHECK(!editorBox->isVisible());
	QTest::keyClick(tasWin, Qt::Key_Up);
	CHECK(waitUntil([&] { return dialOf(pianoRoll, 2, dialCol) == 1; }));
	QTest::keyClick(tasWin, Qt::Key_Down);
	CHECK(waitUntil([&] { return dialOf(pianoRoll, 2, dialCol) == 0; }));

	/* 2. Double-click opens inline editor over cell; typing -42 + Return saves without triggering '4'/'2' hotkeys */
	QTest::mouseDClick(tasWin, Qt::LeftButton, Qt::NoModifier, cellCenter(2, dialCol));
	CHECK(waitUntil([&] { return editorBox->isVisible() && editorInput->hasActiveFocus(); }));
	CHECK(editorBox->x() >= r2.x() - 1 && editorBox->x() <= r2.x() + 1);
	CHECK(editorBox->y() <= r2.y() + 1 && editorBox->y() + editorBox->height() >= r2.bottom() - 1);
	for (char ch : {'-', '4', '2'}) QTest::keyClick(tasWin, ch);
	CHECK(digitHotkeyHits == 0);
	QTest::keyClick(tasWin, Qt::Key_Return);
	CHECK(waitUntil([&] { return !editorBox->isVisible() && dialOf(pianoRoll, 2, dialCol) == -42; }));
	CHECK(digitHotkeyHits == 0);
	CHECK(waitUntil([&] { return roll->hasActiveFocus(); }));

	/* 3. Over-range input 999 clamps to 100 on Numpad Enter */
	QTest::mouseDClick(tasWin, Qt::LeftButton, Qt::NoModifier, cellCenter(2, dialCol));
	CHECK(waitUntil([&] { return editorBox->isVisible() && editorInput->hasActiveFocus(); }));
	for (char ch : {'9', '9', '9'}) QTest::keyClick(tasWin, ch);
	QTest::keyClick(tasWin, Qt::Key_Enter, Qt::KeypadModifier);
	CHECK(waitUntil([&] { return !editorBox->isVisible() && dialOf(pianoRoll, 2, dialCol) == 100; }));

	/* 4. Escape cancels inline edit and restores focus to roll without modifying value */
	QTest::mouseDClick(tasWin, Qt::LeftButton, Qt::NoModifier, cellCenter(2, dialCol));
	CHECK(waitUntil([&] { return editorBox->isVisible() && editorInput->hasActiveFocus(); }));
	for (char ch : {'5', '5'}) QTest::keyClick(tasWin, ch);
	QTest::keyClick(tasWin, Qt::Key_Escape);
	CHECK(waitUntil([&] { return !editorBox->isVisible() && roll->hasActiveFocus(); }));
	CHECK(dialOf(pianoRoll, 2, dialCol) == 100);

	/* 5. Clicking away commits typed value before handling the click on another cell */
	QTest::mouseDClick(tasWin, Qt::LeftButton, Qt::NoModifier, cellCenter(2, dialCol));
	CHECK(waitUntil([&] { return editorBox->isVisible() && editorInput->hasActiveFocus(); }));
	for (char ch : {'3', '3'}) QTest::keyClick(tasWin, ch);
	QTest::mouseClick(tasWin, Qt::LeftButton, Qt::NoModifier, cellCenter(4, dialCol));
	CHECK(waitUntil([&] { return !editorBox->isVisible() && dialOf(pianoRoll, 2, dialCol) == 33; }));
	CHECK(waitUntil([&] { return pianoRoll.pickedFrame.get() == 4; }));

	/* 6. Clicking a button cell unpicks the analog cell and restores Up/Down frame navigation */
	const QRectF btnRect = roll->cellRect(3, 0);
	CHECK(!btnRect.isEmpty());
	QTest::mouseClick(tasWin, Qt::LeftButton, Qt::NoModifier, roll->mapToScene(btnRect.center()).toPoint());
	CHECK(waitUntil([&] { return pianoRoll.pickedAxis.get() == -1; }));
	CHECK(pianoRoll.selectFirst.get() == 3);
	QTest::keyClick(tasWin, Qt::Key_Up);
	CHECK(waitUntil([&] { return pianoRoll.selectFirst.get() == 2; }));

	/* 7. Escape when picked (and not inline-editing) unpicks; clicking empty space unpicks */
	QTest::mouseClick(tasWin, Qt::LeftButton, Qt::NoModifier, cellCenter(2, dialCol));
	CHECK(waitUntil([&] { return pianoRoll.pickedAxis.get() == 0; }));
	QTest::keyClick(tasWin, Qt::Key_Escape);
	CHECK(waitUntil([&] { return pianoRoll.pickedAxis.get() == -1; }));
	QTest::mouseClick(tasWin, Qt::LeftButton, Qt::NoModifier, cellCenter(2, dialCol));
	CHECK(waitUntil([&] { return pianoRoll.pickedAxis.get() == 0; }));
	const QRectF r7 = roll->cellRect(7, dialCol);
	const QPoint belowRows = roll->mapToScene(QPointF(r7.center().x(), std::min(roll->height() - 10.0, r7.bottom() + 20.0))).toPoint();
	QTest::mouseClick(tasWin, Qt::LeftButton, Qt::NoModifier, belowRows);
	CHECK(waitUntil([&] { return pianoRoll.pickedAxis.get() == -1; }));

	/* 8. Rotated mode (horizontal: true): double-click opens editor with readable width and commits */
	pianoRoll.horizontal.set(true);
	QTest::qWait(80);
	const QRectF rotRect = roll->cellRect(2, dialCol);
	CHECK(!rotRect.isEmpty());
	QTest::mouseDClick(tasWin, Qt::LeftButton, Qt::NoModifier, roll->mapToScene(rotRect.center()).toPoint());
	CHECK(waitUntil([&] { return editorBox->isVisible() && editorInput->hasActiveFocus(); }));
	CHECK(editorBox->width() >= rotRect.height() - 1);
	CHECK(editorBox->x() >= 0 && editorBox->x() + editorBox->width() <= roll->width() + 0.5);
	for (char ch : {'-', '1', '7'}) QTest::keyClick(tasWin, ch);
	QTest::keyClick(tasWin, Qt::Key_Return);
	CHECK(waitUntil([&] { return !editorBox->isVisible() && dialOf(pianoRoll, 2, dialCol) == -17; }));
	pianoRoll.horizontal.set(false);
	QTest::qWait(80);

	/* 9. Clicking empty space below the last row in the frame-number column unpicks (issue 860) */
	QTest::mouseClick(tasWin, Qt::LeftButton, Qt::NoModifier, cellCenter(2, dialCol));
	CHECK(waitUntil([&] { return pianoRoll.pickedAxis.get() == 0 && pianoRoll.pickedFrame.get() == 2; }));
	const QRectF r7Now = roll->cellRect(7, dialCol);
	const QPoint belowFrames = roll->mapToScene(QPointF(24.0, std::min(roll->height() - 10.0, r7Now.bottom() + 20.0))).toPoint();
	QTest::mouseClick(tasWin, Qt::LeftButton, Qt::NoModifier, belowFrames);
	CHECK(waitUntil([&] { return pianoRoll.pickedAxis.get() == -1 && pianoRoll.pickedFrame.get() == -1 && pianoRoll.pickedColumn.get() == -1; }));

	/* 10. Clicking a control in TAStudio's side panel unpicks the analog cell without swallowing the click (issue 860) */
	QTest::mouseClick(tasWin, Qt::LeftButton, Qt::NoModifier, cellCenter(2, dialCol));
	CHECK(waitUntil([&] { return pianoRoll.pickedAxis.get() == 0 && pianoRoll.pickedFrame.get() == 2; }));
	QQuickItem *recordingMode = findItem(QStringLiteral("recordingMode"));
	CHECK(recordingMode != nullptr);
	if (recordingMode != nullptr)
	{
		const bool wasRecording = session.recordingMode.get();
		const QPoint cbAt = recordingMode->mapToScene(QPointF(10, recordingMode->height() / 2)).toPoint();
		CHECK(cbAt.x() >= 0 && cbAt.x() < tasWin->width() && cbAt.y() >= 0 && cbAt.y() < tasWin->height());
		QTest::mouseClick(tasWin, Qt::LeftButton, Qt::NoModifier, cbAt);
		CHECK(waitUntil([&] { return pianoRoll.pickedAxis.get() == -1 && pianoRoll.pickedFrame.get() == -1 && pianoRoll.pickedColumn.get() == -1; }));
		CHECK(waitUntil([&] { return session.recordingMode.get() != wasRecording; }));
		session.recordingMode.set(wasRecording);
	}

	/* 11. Moving keyboard focus to another control in TAStudio unpicks the analog cell (issue 860) */
	QTest::mouseClick(tasWin, Qt::LeftButton, Qt::NoModifier, cellCenter(2, dialCol));
	CHECK(waitUntil([&] { return pianoRoll.pickedAxis.get() == 0 && pianoRoll.pickedFrame.get() == 2; }));
	QQuickItem *turboSeek = findItem(QStringLiteral("turboSeek"));
	CHECK(turboSeek != nullptr);
	if (turboSeek != nullptr)
	{
		turboSeek->forceActiveFocus(Qt::TabFocusReason);
		CHECK(waitUntil([&] { return pianoRoll.pickedAxis.get() == -1 && pianoRoll.pickedFrame.get() == -1 && pianoRoll.pickedColumn.get() == -1; }));
	}

	/* 12. The picked analog cell's border is 1 pixel translucent and drawn behind the digits, so the
	 * bottom of the integer value is never hidden by a thick opaque stroke (issue 860) */
	QTest::mouseClick(tasWin, Qt::LeftButton, Qt::NoModifier, cellCenter(2, dialCol));
	CHECK(waitUntil([&] { return pianoRoll.pickedAxis.get() == 0 && pianoRoll.pickedFrame.get() == 2; }));
	QTest::qWait(50);
	const QImage imgPicked = tasWin->grabWindow();
	QTest::keyClick(tasWin, Qt::Key_Escape);
	CHECK(waitUntil([&] { return pianoRoll.pickedAxis.get() == -1; }));
	QTest::qWait(50);
	const QImage imgUnpicked = tasWin->grabWindow();
	const QRectF c2Scene(roll->mapToScene(roll->cellRect(2, dialCol).topLeft()), roll->cellRect(2, dialCol).size());
	const QColor lit = QGuiApplication::palette().color(QPalette::Highlight);
	const QColor bgUnpicked = imgUnpicked.pixelColor(static_cast<int>(c2Scene.left()) + 3, static_cast<int>(c2Scene.top()) + 3);
	const QColor ink = QGuiApplication::palette().color(QPalette::HighlightedText);
	const int x0 = static_cast<int>(c2Scene.left()), y0 = static_cast<int>(c2Scene.top());
	const int x1 = static_cast<int>(c2Scene.right()) - 1, y1 = static_cast<int>(c2Scene.bottom()) - 1;
	/* the inner bottom edge is drawn when picked and gone when unpicked, and is translucent (not solid lit) */
	const QColor pickedBottom = imgPicked.pixelColor(x0 + 3, y1);
	const QColor unpickedBottom = imgUnpicked.pixelColor(x0 + 3, y1);
	const QColor pickedAboveBottom = imgPicked.pixelColor(x0 + 3, y1 - 1);
	CHECK(pickedBottom != unpickedBottom);
	CHECK(pickedBottom != lit);
	/* row y1 - 1 is interior fill, not a second border pixel: same color as the interior above it */
	CHECK(pickedAboveBottom == imgPicked.pixelColor(x0 + 3, y0 + 3));
	/* every core text glyph pixel from the unpicked cell keeps its exact ink color when picked */
	int inkPixels = 0, obscuredInk = 0;
	for (int py = y0 + 1; py <= y1; py++)
		for (int px = x0 + 2; px < x1 - 1; px++)
			if (imgUnpicked.pixelColor(px, py) == ink && imgUnpicked.pixelColor(px, py) != bgUnpicked)
			{
				inkPixels++;
				if (imgPicked.pixelColor(px, py) != ink) obscuredInk++;
			}
	std::printf("picked analog cell (%d,%d..%d,%d): inkPixels=%d obscuredInk=%d bottom=%s above=%s lit=%s\n",
		x0, y0, x1, y1, inkPixels, obscuredInk, qPrintable(pickedBottom.name()), qPrintable(pickedAboveBottom.name()), qPrintable(lit.name()));
	CHECK(inkPixels > 0 && obscuredInk == 0);

	session.run("close", {}, error);
	waitUntil([&] { return !session.isOpen.get(); }, 2000);
	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
