#pragma once
/* What the person's own devices hold, for Lua's input library as Chimera
 * has it: the keys down (by Chimera's names, whatever they are bound to),
 * the gamepads' buttons, and the pointer over the picture - where, in the
 * machine's pixels, its buttons and its wheel. The window tells it. */

#include <optional>
#include <set>
#include <string>
#include <vector>

#include "chimera/vm/session_vm.hpp"
#include "chimera/vm/view_model.hpp"

namespace chimera::vm {

class HostInputViewModel : public ViewModel
{
public:
	HostInputViewModel(Dispatcher &dispatcher, SessionViewModel &session);

	/* a key down or up, by its name */
	void key(const std::string &name, bool down);
	/* every key let go (the window lost the keyboard) */
	void releaseKeys() { keys_.clear(); }

	/* virtual keyboard and pointer input overlaid for running Lua scripts via
	 * MCP lua_input (issue 876): kept separate from real window events so focus
	 * loss or pointer jitter does not disturb it, and cleared when the MCP
	 * server stops or disconnects */
	void setAgentKey(const std::string &name, bool down);
	void setAgentMouse(std::optional<int64_t> x, std::optional<int64_t> y, int64_t buttonsSet, int64_t buttonsClear,
		std::optional<int64_t> wheel, std::optional<int64_t> wheelDelta);
	void clearAgentInput();
	bool hasAgentKey(const std::string &name) const { return agentKeys_.count(name) != 0; }
	bool agentMouseActive() const { return agentMouseActive_; }
	std::vector<std::string> effectiveKeys() const;
	int64_t effectiveMouseX() const { return agentMouseActive_ ? agentMouseX_ : mouseX.get(); }
	int64_t effectiveMouseY() const { return agentMouseActive_ ? agentMouseY_ : mouseY.get(); }
	int64_t effectiveMouseButtons() const { return agentMouseActive_ ? agentMouseButtons_ : mouseButtons.get(); }
	int64_t effectiveMouseWheel() const { return agentMouseActive_ ? agentMouseWheel_ : mouseWheel.get(); }

	/* the pointer over the picture, in the machine's pixels */
	Property<int64_t> mouseX{0}, mouseY{0};
	/* its buttons held: 1 left, 2 middle, 4 right, 8 and 16 the side ones */
	Property<int64_t> mouseButtons{0};
	/* the wheel turned, in notches of 120, so far */
	Property<int64_t> mouseWheel{0};

	static constexpr int64_t kLeft = 1, kMiddle = 2, kRight = 4, kX1 = 8, kX2 = 16;

private:
	SessionViewModel &session_;
	std::set<std::string> keys_;
	std::set<std::string> agentKeys_;
	bool agentMouseActive_ = false;
	int64_t agentMouseX_ = 0, agentMouseY_ = 0, agentMouseButtons_ = 0, agentMouseWheel_ = 0;
};

} // namespace chimera::vm
