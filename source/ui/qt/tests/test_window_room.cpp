/* Tool windows that keep room for what they hold, over the view models the
 * program uses, in the program's own style:
 * - RAM Search at its least size (issue 742): the side's boxes, lists and
 *   buttons are whole inside the window, the Search button too, and keep a
 *   margin from the bar between the side and the list.
 * - The Cache Manager (issue 743), with sixty entries: its header has no
 *   empty room under its text; the list is no wider than its columns in a
 *   wide window; it has no scroll bar along its bottom at its first width,
 *   and has one when the window is narrower than the columns; and an entry
 *   removed leaves the list scrolled where it was.
 *   test-window-room <work folder> */
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>

#include "chimera/vm/cache_manager_vm.hpp"
#include "chimera/vm/input_log.hpp"
#include "chimera/vm/ram_search_vm.hpp"
#include "chimera/vm/session_vm.hpp"
#include "../file_places.hpp"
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

/* the view models' work, into Qt's event loop, as the window has it */
class QtDispatcher : public vm::Dispatcher
{
public:
	explicit QtDispatcher(QObject *context) : context_(context) {}
	void post(std::function<void()> fn) override { QMetaObject::invokeMethod(context_, std::move(fn), Qt::QueuedConnection); }

private:
	QObject *context_;
};

QQuickItem *findNamed(QQuickItem *item, const QString &name)
{
	if (item->objectName() == name) return item;
	for (QQuickItem *child : item->childItems())
		if (QQuickItem *found = findNamed(child, name)) return found;
	return nullptr;
}

/* every item of a kind under an item, shown ones */
void findAll(QQuickItem *item, const char *kind, QList<QQuickItem *> &out)
{
	if (!item->isVisible()) return;
	/* inherits: the style's controls are QML types of their own (Button_QMLTYPE_...), made from Qt's */
	if (item->inherits(kind)) out.push_back(item);
	for (QQuickItem *child : item->childItems()) findAll(child, kind, out);
}

QRectF inScene(QQuickItem *item) { return QRectF(item->mapToScene(QPointF(0, 0)), QSizeF(item->width(), item->height())); }

QQuickWindow *show(QQmlApplicationEngine &engine, const char *qml)
{
	const int before = int(engine.rootObjects().size());
	engine.loadData(qml);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(before));
	if (window == nullptr) return nullptr;
	window->show();
	return QTest::qWaitForWindowExposed(window) ? window : nullptr;
}

void ramSearch(QQmlApplicationEngine &engine)
{
	QQuickWindow *window = show(engine, "import QtQuick\nimport \"qrc:/chimera\"\nRamSearch { vm: searchVm }\n");
	CHECK(window != nullptr);
	if (window == nullptr) return;
	window->resize(window->minimumWidth(), window->minimumHeight());
	QTest::qWait(200);
	std::printf("RAM Search at its least size: %dx%d\n", window->width(), window->height());
	QQuickItem *side = findNamed(window->contentItem(), QStringLiteral("ramSearchSide"));
	QQuickItem *search = findNamed(window->contentItem(), QStringLiteral("ramSearchButton"));
	CHECK(side != nullptr && search != nullptr);
	if (side == nullptr || search == nullptr) return;
	/* the window's content: what lies between the tool bar and the line under it */
	const QRectF content = inScene(window->contentItem());
	/* where the side begins: the bar between it and the list is just left of it */
	const qreal sideLeft = side->parentItem()->mapToScene(QPointF(0, 0)).x();
	QList<QQuickItem *> controls;
	for (const char *kind : {"QQuickButton", "QQuickComboBox", "QQuickRadioButton", "QQuickCheckBox", "QQuickTextField", "QQuickGroupBox",
			 "QQuickLabel"})
		findAll(side, kind, controls);
	CHECK(controls.size() > 10);
	int outside = 0, crowded = 0;
	for (QQuickItem *c : controls)
	{
		const QRectF r = inScene(c);
		if (r.left() < content.left() || r.right() > content.right() + 0.5 || r.top() < content.top() || r.bottom() > content.bottom() + 0.5)
		{
			outside++;
			std::fprintf(stderr, "  %s \"%s\" at %.0f,%.0f %.0fx%.0f is not wholly in the window's content (%.0f,%.0f %.0fx%.0f)\n",
				c->metaObject()->className(), qPrintable(c->property("text").toString()), r.x(), r.y(), r.width(), r.height(), content.x(),
				content.y(), content.width(), content.height());
		}
		if (r.left() < sideLeft + 6)
		{
			crowded++;
			std::fprintf(stderr, "  %s \"%s\" starts %.0f pixels from the bar beside the list\n", c->metaObject()->className(),
				qPrintable(c->property("text").toString()), r.left() - sideLeft);
		}
	}
	const QRectF button = inScene(search);
	std::printf("the Search button at %.0f,%.0f %.0fx%.0f, the content %.0f to %.0f down; %lld controls, %d not whole, %d by the bar\n",
		button.x(), button.y(), button.width(), button.height(), content.top(), content.bottom(), static_cast<long long>(controls.size()),
		outside, crowded);
	CHECK(search->isVisible() && button.bottom() <= content.bottom() + 0.5);
	CHECK(outside == 0);
	CHECK(crowded == 0);
	window->hide();
}

void cacheManager(QQmlApplicationEngine &engine, vm::CacheManagerViewModel &caches)
{
	QQuickWindow *window = show(engine, "import QtQuick\nimport \"qrc:/chimera\"\nCacheManager { vm: cachesVm }\n");
	CHECK(window != nullptr);
	if (window == nullptr) return;
	QQuickItem *list = findNamed(window->contentItem(), QStringLiteral("cacheList"));
	QQuickItem *grid = findNamed(window->contentItem(), QStringLiteral("cacheGrid"));
	QQuickItem *header = findNamed(window->contentItem(), QStringLiteral("cacheHeader"));
	CHECK(list != nullptr && grid != nullptr && header != nullptr);
	if (list == nullptr || grid == nullptr || header == nullptr) return;
	CHECK(QTest::qWaitFor([&] { return list->property("count").toInt() == 60; }, 5000));
	QTest::qWait(100);
	/* the scroll bar along the list's bottom */
	auto sideways = [&]() -> QQuickItem * {
		QList<QQuickItem *> bars;
		findAll(grid, "QQuickScrollBar", bars);
		for (QQuickItem *b : bars)
			if (b->property("orientation").toInt() == Qt::Horizontal) return b;
		return nullptr;
	};

	/* the header as tall as its text */
	const qreal room = header->height() - header->property("contentHeight").toReal();
	std::printf("the Cache Manager's header: %.0f high for %.0f of text\n", header->height(), header->property("contentHeight").toReal());
	CHECK(room <= 1);

	/* at its first width, the columns fit: nothing to scroll sideways to */
	const QRectF lastHeading = [&] {
		QList<QQuickItem *> labels;
		findAll(grid, "QQuickLabel", labels);
		QRectF last;
		for (QQuickItem *l : labels)
			if (l->property("text").toString().startsWith(QStringLiteral("cache_manager.last_modified")) ||
				l->property("text").toString().startsWith(QStringLiteral("Last modified")))
				last = inScene(l);
		return last;
	}();
	std::printf("at %d wide: the grid %.0f wide, its last heading ends at %.0f, its bar along the bottom %s\n", window->width(), grid->width(),
		lastHeading.right(), sideways() != nullptr ? "shown" : "not shown");
	CHECK(lastHeading.width() > 0);
	CHECK(sideways() == nullptr);

	/* wider: the grid stays as wide as its columns and the scroll bar beside them */
	window->resize(2400, window->height());
	QTest::qWait(150);
	const QRectF g = inScene(grid);
	std::printf("at %d wide: the grid ends at %.0f, its last heading at %.0f\n", window->width(), g.right(), lastHeading.right());
	CHECK(g.right() <= lastHeading.right() + 16);
	CHECK(sideways() == nullptr);

	/* narrower than its columns: it scrolls sideways */
	window->resize(window->minimumWidth(), window->height());
	QTest::qWait(150);
	std::printf("at %d wide: its bar along the bottom %s\n", window->width(), sideways() != nullptr ? "shown" : "not shown");
	CHECK(sideways() != nullptr);

	/* scrolled part way down, an entry removed (Remove Ticked, said yes to): the list stays there */
	window->resize(1500, 400);
	QTest::qWait(150);
	const qreal most = list->property("contentHeight").toReal() - list->height();
	CHECK(most > 300);
	list->setProperty("contentY", 300.0);
	QTest::qWait(50);
	QObject *ask = window->findChild<QObject *>(QStringLiteral("cacheRemoveAsk"));
	if (ask == nullptr)
		for (QObject *o : window->findChildren<QObject *>())
			if (QString::fromLatin1(o->metaObject()->className()).contains(QLatin1String("MessageDialog"))) ask = o;
	CHECK(ask != nullptr);
	if (ask == nullptr) return;
	ask->setProperty("places", QStringLiteral("0"));
	QMetaObject::invokeMethod(ask, "accepted");
	CHECK(QTest::qWaitFor([&] { return list->property("count").toInt() == 59; }, 3000));
	QTest::qWait(150);
	std::printf("an entry removed with the list scrolled 300 down: %s; scrolled %.0f down after\n", caches.status.get().c_str(),
		list->property("contentY").toReal());
	CHECK(std::abs(list->property("contentY").toReal() - 300) <= 1);
	window->hide();
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	if (argc < 2)
	{
		std::fprintf(stderr, "usage: test-window-room <work folder>\n");
		return 2;
	}
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));
	const fs::path work = fs::absolute(argv[1]);
	std::error_code ec;
	fs::remove_all(work, ec);
	/* sixty caches, each another project's, that project gone */
	for (int i = 0; i < 60; i++)
	{
		char id[32];
		std::snprintf(id, sizeof id, "%016X", 0xA000 + i);
		fs::create_directories(work / "cache" / id);
		std::ofstream(work / "cache" / id / "about.json")
			<< "{\"title\": \"Game " << i << "\", \"projectPath\": \"/no/such/game" << i << ".chimeraProject\", \"core\": \"Synth\"}";
		std::ofstream(work / "cache" / id / "history.bin") << std::string(100 + i, 'z');
	}

	QtDispatcher d(&app);
	vm::InputLog inputs;
	vm::SessionViewModel session(d, inputs);
	vm::RamSearchViewModel search(d, session);
	vm::CacheManagerViewModel caches(d);
	caches.cacheFolder.set((work / "cache").string());
	qt::QmlViewModel searchQml(search), cachesQml(caches);

	QQmlApplicationEngine engine;
	qt::PortalFileChooser portalChooser;
	qt::FilePlaces filePlaces;
	engine.rootContext()->setContextProperty(QStringLiteral("portalChooser"), &portalChooser);
	engine.rootContext()->setContextProperty(QStringLiteral("filePlaces"), &filePlaces);
	engine.rootContext()->setContextProperty(QStringLiteral("searchVm"), &searchQml);
	engine.rootContext()->setContextProperty(QStringLiteral("cachesVm"), &cachesQml);

	ramSearch(engine);
	cacheManager(engine, caches);

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
