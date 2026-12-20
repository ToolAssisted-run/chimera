/* Lua Console Output past 10,000 lines (issue 857): trimming old lines from
 * the front must not reset the 10,000-row ListView model or scroll synchronously
 * on every print.
 *   test-lua-console-output */
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTest>

#include <chrono>
#include <cstdio>
#include <functional>
#include <string>

#include "chimera/vm/lua_bridge.hpp"
#include "chimera/vm/lua_console_vm.hpp"
#include "../qml_view_model.hpp"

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

const char *const kWindow = R"(
import QtQuick
import "qrc:/chimera"
LuaConsole {
    vm: console; visible: true; width: 700; height: 400
    localPath: (url) => decodeURIComponent(url.toString().replace(/^file:\/\/(\/(?=[A-Za-z]:))?/, ""))
}
)";

QQuickItem *itemNamed(QQuickItem *item, const QString &name)
{
	if (item == nullptr) return nullptr;
	if (item->objectName() == name) return item;
	for (QQuickItem *child : item->childItems())
		if (QQuickItem *found = itemNamed(child, name)) return found;
	return nullptr;
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	QQuickStyle::setStyle(QStringLiteral("ChimeraStyle"));

	QtDispatcher d(&app);
	vm::LuaBridge lua;
	vm::LuaConsoleViewModel console(d, lua);
	qt::QmlViewModel consoleQml(console);

	QQmlApplicationEngine engine;
	engine.rootContext()->setContextProperty(QStringLiteral("console"), &consoleQml);
	engine.loadData(kWindow);
	auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(window != nullptr);
	if (window == nullptr) return 1;
	CHECK(QTest::qWaitForWindowExposed(window));

	QQuickItem *output = itemNamed(window->contentItem(), QStringLiteral("luaOutput"));
	CHECK(output != nullptr);
	if (output == nullptr) return 1;

	vm::RowModel &rows = *console.rowLists()[0].model;
	int64_t resets = 0, resetsAfter10k = 0;
	bool past10k = false;
	vm::Connection watch = rows.reset.connect([&] {
		resets++;
		if (past10k) resetsAfter10k++;
	});

	auto appendRange = [&](int from, int to) {
		const auto t0 = std::chrono::steady_clock::now();
		for (int i = from; i < to; i++)
		{
			if (i > from && i % 50 == 0)
			{
				console.frameDone();
				QCoreApplication::processEvents();
			}
			console.append("msg " + std::to_string(i) + "\n");
		}
		console.frameDone();
		QCoreApplication::processEvents();
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	};

	const double first2kMs = appendRange(0, 2000);
	const double mid8kMs = appendRange(2000, 10000);
	(void)mid8kMs;
	past10k = true;
	const double past10kMs = appendRange(10000, 12000);

	std::string firstLine, lastLine;
	vm::fromValue(rows.cell(0, 0), firstLine);
	vm::fromValue(rows.cell(rows.rowCount() - 1, 0), lastLine);
	std::printf("lua console output: first2k=%.1f ms, past10k=%.1f ms, resets=%lld, resetsAfter10k=%lld, count=%d\n",
		first2kMs, past10kMs, static_cast<long long>(resets), static_cast<long long>(resetsAfter10k), output->property("count").toInt());

	CHECK(resetsAfter10k == 0);
	CHECK(console.lines.get() == 10000 && rows.rowCount() == 10000);
	CHECK(output->property("count").toInt() == 10000);
	CHECK(firstLine == "msg 2000" && lastLine == "msg 11999");

	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
