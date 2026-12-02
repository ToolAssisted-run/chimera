#pragma once
/* What Chimera puts at the end of every tool window's Settings menu, kept per
 * tool: Save Window Position (on unless turned off: the window opens where
 * it was left, at the size it had), Stay on Top, Float From Main Window
 * (off: the window belongs to the main window, above it and minimized with
 * it), and Restore Defaults. One JSON object, by tool name, remembered:
 * {"luaConsole": {"save": true, "top": false, "float": false, "x": 10,
 * "y": 20, "w": 760, "h": 460}}. */

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "chimera/vm/view_model.hpp"

namespace chimera::vm {

class ToolWindowsViewModel : public ViewModel
{
public:
	explicit ToolWindowsViewModel(Dispatcher &dispatcher);

	Property<std::string> settings{"{}"};
	/* a tool window asked to be shown (by a script: Chimera's client.opentasstudio), by --show's names; the
	 * window shows it and the request goes; and the program asked to close with an exit code (client.exit) */
	Property<std::string> showAsked;
	Property<int64_t> exitAsked{-1};

	/* a tool's option ("save", "top", "float"), as it is or by default */
	bool option(const std::string &tool, const std::string &name) const;

	/* A place on the screens, in the desktop's pixels */
	struct Area
	{
		int64_t x = 0, y = 0, w = 0, h = 0;
		bool operator==(const Area &) const = default;
	};
	/* where a window goes to be seen whole (issue 704): its frame, title bar
	 * and edges included, moved onto the screen it is most on, else the one
	 * nearest it, and made no larger than that screen's free area (without
	 * the taskbar); a window already whole on a screen stays where it is.
	 * screens: each screen's free area; none leaves the window as it is */
	static Area keptOnScreen(const Area &frame, const std::vector<Area> &screens);

	/* What only the window can do or say, for scripts (Chimera's client
	 * library), given by the program: a screenshot to a file ("" for the
	 * usual name and folder), the picture to the clipboard, the window sized
	 * again to its scale, and the main window's place on the screen */
	std::function<void(const std::string &path)> screenshot;
	std::function<void()> screenshotToClipboard, resizeWindow;
	std::function<std::pair<int64_t, int64_t>()> windowPosition;
};

} // namespace chimera::vm
