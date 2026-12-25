#include "chimera/vm/host_input_vm.hpp"

namespace chimera::vm {

HostInputViewModel::HostInputViewModel(Dispatcher &dispatcher, SessionViewModel &session)
	: ViewModel("input", dispatcher), session_(session)
{
	expose("mouseX", "the pointer across the picture, in the machine's pixels", mouseX, true);
	expose("mouseY", "the pointer down the picture, in the machine's pixels", mouseY, true);
	expose("mouseButtons", "the pointer's buttons held: 1 left, 2 middle, 4 right, 8 and 16 the side ones", mouseButtons, true);
	expose("mouseWheel", "the wheel turned so far, in notches of 120", mouseWheel, true);
	command("held", "what is held, a name a line: keys, gamepad buttons, and the pointer's buttons as WMouse L, R, M, 1 and 2",
		{}, [this](const Args &, std::string &) -> Value {
			std::set<std::string> seen;
			std::string out;
			auto add = [&](const std::string &n) {
				if (n.empty() || !seen.insert(n).second) return;
				out += (out.empty() ? "" : "\n") + n;
			};
			for (const std::string &k : keys_) add(k);
			for (const std::string &k : agentKeys_) add(k);
			for (const std::string &p : session_.padsHeld()) add(p);
			const int64_t b = effectiveMouseButtons();
			if (b & kLeft) add("WMouse L");
			if (b & kRight) add("WMouse R");
			if (b & kMiddle) add("WMouse M");
			if (b & kX1) add("WMouse 1");
			if (b & kX2) add("WMouse 2");
			return out;
		});
	command("mouse", "effective pointer state as \"x y buttons wheel\" (agent overlay when active, else the window's pointer)",
		{}, [this](const Args &, std::string &) -> Value {
			return std::to_string(effectiveMouseX()) + " " + std::to_string(effectiveMouseY()) + " " +
				std::to_string(effectiveMouseButtons()) + " " + std::to_string(effectiveMouseWheel());
		});
}

void HostInputViewModel::key(const std::string &name, bool down)
{
	if (down) keys_.insert(name);
	else keys_.erase(name);
}

void HostInputViewModel::setAgentKey(const std::string &name, bool down)
{
	if (name.empty()) return;
	if (down) agentKeys_.insert(name);
	else agentKeys_.erase(name);
}

void HostInputViewModel::setAgentMouse(std::optional<int64_t> x, std::optional<int64_t> y, int64_t buttonsSet, int64_t buttonsClear,
	std::optional<int64_t> wheel, std::optional<int64_t> wheelDelta)
{
	if (!agentMouseActive_)
	{
		agentMouseX_ = mouseX.get();
		agentMouseY_ = mouseY.get();
		agentMouseButtons_ = mouseButtons.get();
		agentMouseWheel_ = mouseWheel.get();
		agentMouseActive_ = true;
	}
	if (x) agentMouseX_ = *x;
	if (y) agentMouseY_ = *y;
	agentMouseButtons_ = (agentMouseButtons_ & ~buttonsClear) | buttonsSet;
	if (wheel) agentMouseWheel_ = *wheel;
	if (wheelDelta) agentMouseWheel_ += *wheelDelta;
}

void HostInputViewModel::clearAgentInput()
{
	agentKeys_.clear();
	agentMouseActive_ = false;
	agentMouseButtons_ = 0;
}

std::vector<std::string> HostInputViewModel::effectiveKeys() const
{
	std::set<std::string> merged = keys_;
	merged.insert(agentKeys_.begin(), agentKeys_.end());
	return {merged.begin(), merged.end()};
}

} // namespace chimera::vm
