/* Lua's forms in the window, over the view model the program uses: each
 * form's window holds its own controls and no other form's; closing one
 * form leaves every other form's window as it was, never built again; and
 * forms.destroyall with many forms open closes them all without building a
 * window. Before, every window held a copy of every form's controls, and
 * each form closed rebuilt every window left: with 80 forms open,
 * forms.destroyall ran for minutes while the memory grew by gigabytes.
 *   test-lua-forms-window */
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QPointer>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <string>

#include "chimera/vm/forms_vm.hpp"
#include "../qml_view_model.hpp"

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

const char *const kWindow = R"(
import QtQuick
import "qrc:/chimera"
Window {
    id: main
    width: 200; height: 100
    visible: true
    LuaForms { vm: forms; mainWindow: main }
}
)";

/* the forms' windows open now, by their handles */
std::map<int64_t, QPointer<QQuickWindow>> formWindows()
{
	std::map<int64_t, QPointer<QQuickWindow>> out;
	for (QWindow *w : QGuiApplication::topLevelWindows())
		if (auto *q = qobject_cast<QQuickWindow *>(w); q != nullptr && q->objectName().startsWith(QLatin1String("luaForm")))
			out[q->property("formHandle").toLongLong()] = q;
	return out;
}

/* the controls a window holds: the items that have a control's handle */
int controlsIn(QQuickItem *item)
{
	int n = item->property("kind").isValid() && item->property("handle").isValid() ? 1 : 0;
	for (QQuickItem *child : item->childItems()) n += controlsIn(child);
	return n;
}

/* the window's work done, the windows taken away let go */
void settle()
{
	for (int i = 0; i < 3; i++)
	{
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QCoreApplication::processEvents();
	}
}

} // namespace

int main(int argc, char **argv)
{
	QGuiApplication app(argc, argv);
	QQuickStyle::setStyle(QStringLiteral("Fusion"));
	QtDispatcher d(&app);
	vm::FormsViewModel forms(d);
	qt::QmlViewModel formsQml(forms);
	std::string error;

	QQmlApplicationEngine engine;
	engine.rootContext()->setContextProperty(QStringLiteral("forms"), &formsQml);
	engine.loadData(kWindow);
	auto *main = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
	CHECK(main != nullptr);
	if (main == nullptr) return 1;
	/* every window made for a form, counted as the Instantiator makes it */
	QObject *instantiator = nullptr;
	for (QObject *o : main->findChildren<QObject *>())
		if (QByteArray(o->metaObject()->className()).startsWith("QQmlInstantiator")) instantiator = o;
	CHECK(instantiator != nullptr);
	if (instantiator == nullptr) return 1;
	/* the windows it makes, counted as it says it made one */
	QSignalSpy made(instantiator, SIGNAL(objectAdded(int, QObject *)));
	CHECK(made.isValid());
	CHECK(QTest::qWaitForWindowExposed(main));

	/* 20 forms of five controls each, their controls made after all the forms,
	 * one form's at a time from the last form (so every list is long) */
	const int count = 20, perForm = 5;
	std::vector<int64_t> handles;
	for (int i = 0; i < count; i++)
		handles.push_back(std::get<int64_t>(*forms.run("newForm", {int64_t{200}, int64_t{150}, std::string("Form")}, error)));
	for (int k = 0; k < perForm; k++)
		for (int64_t f : handles)
			CHECK(std::get<int64_t>(*forms.run("button", {f, std::string("Go"), int64_t{5}, int64_t{5 + 25 * k}}, error)) > 0);
	settle();
	auto open = formWindows();
	CHECK(static_cast<int>(open.size()) == count);
	/* each window: its own five controls, not every form's hundred */
	int most = 0;
	for (auto &[h, w] : open)
		if (w != nullptr) most = std::max(most, controlsIn(w->contentItem()));
	std::printf("controls in a form's window: %d at most (%d forms of %d)\n", most, count, perForm);
	CHECK(most == perForm);

	CHECK(made.count() == count);

	/* one form closed: only its window goes, every other one is the same window */
	made.clear();
	CHECK(forms.run("destroy", {handles[5]}, error) == vm::Value(true));
	settle();
	auto after = formWindows();
	int kept = 0;
	for (auto &[h, w] : open)
		if (h != handles[5] && w != nullptr && after.count(h) == 1 && after[h] == w) kept++;
	std::printf("one form closed: %d of the other %d windows kept\n", kept, count - 1);
	CHECK(after.size() == static_cast<size_t>(count - 1) && after.count(handles[5]) == 0);
	std::printf("windows built again: %d\n", static_cast<int>(made.count()));
	CHECK(kept == count - 1 && made.count() == 0);

	/* all closed at once: no window built, none left */
	const int before = instantiator->property("count").toInt();
	made.clear();
	QElapsedTimer t;
	t.start();
	CHECK(forms.run("destroyAll", {}, error).has_value());
	const qint64 ms = t.elapsed();
	settle();
	std::printf("forms.destroyall: %lld ms for %d forms; %d form windows before, %d after, %d built meanwhile\n",
		static_cast<long long>(ms), count - 1, before, instantiator->property("count").toInt(), static_cast<int>(made.count()));
	CHECK(formWindows().empty() && instantiator->property("count").toInt() == 0 && made.count() == 0);
	(void)argc;
	(void)argv;
	std::printf("%d checks, %d failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
