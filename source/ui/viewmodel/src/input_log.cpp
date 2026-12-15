#include "chimera/vm/input_log.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <mutex>
#include <string_view>

#include "chimera/engine.h"

namespace chimera::vm {

std::string movieLineFromBar(const std::string &line)
{
	/* as Chimera reads a line: from its first '|', only
	 * whitespace and the digits 0-9 before it dropped (an editor's indent or
	 * tab, a copied frame number); anything else is left to be refused */
	if (line.empty() || line[0] == '|') return line;
	size_t i = 0;
	while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) i++;
	while (i < line.size() && line[i] >= '0' && line[i] <= '9') i++;
	while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) i++;
	return i < line.size() && line[i] == '|' ? line.substr(i) : line;
}


bool decodeEntry(const ce_session *s, const std::string &line, Buttons &buttons, int32_t *axes)
{
	std::vector<uint8_t> states(static_cast<size_t>(ce_session_button_count(s)));
	if (ce_session_movie_entry_decode(s, line.c_str(), states.data(), axes) != 0) return false;
	buttons = Buttons::fromStates(states.data(), states.size());
	return true;
}

namespace {

/* Running sums over the frames, as a Fenwick tree of blocks of 64 frames:
 * frames 0 to n - 1 summed in steps of the length's bits, then the frames of
 * the last block one by one. One sum for each block, not for each frame,
 * keeps the memory small. */
constexpr size_t kBlock = 64;

void treeAdd(std::vector<int64_t> &tree, size_t frame, int64_t by)
{
	for (size_t i = frame / kBlock + 1; i <= tree.size(); i += i & (~i + 1)) tree[i - 1] += by;
}

template <typename T, typename F> int64_t treeSum(const std::vector<int64_t> &tree, const std::vector<T> &values, size_t n, F value)
{
	n = std::min(n, values.size());
	int64_t sum = 0;
	for (size_t i = std::min(n / kBlock, tree.size()); i > 0; i -= i & (~i + 1)) sum += tree[i - 1];
	for (size_t f = n / kBlock * kBlock; f < n; f++) sum += value(values[f]);
	return sum;
}

/* made again from the values, with room for at least as many as there are */
template <typename T, typename F> void treeBuild(std::vector<int64_t> &tree, const std::vector<T> &values, F value)
{
	size_t n = 64;
	while (n * kBlock < values.size()) n *= 2;
	tree.assign(n, 0);
	for (size_t f = 0; f < values.size(); f++) tree[f / kBlock] += value(values[f]);
	for (size_t i = 1; i <= n; i++)
		if (const size_t up = i + (i & (~i + 1)); up <= n) tree[up - 1] += tree[i - 1];
}

int64_t lagOf(uint8_t v) { return v == 1 ? 1 : 0; }
int64_t lengthOf(int64_t v) { return v > 0 ? v : 0; }
int64_t knownOf(int64_t v) { return v > 0 ? 1 : 0; }

} // namespace

/* The shared lock guards only which machine this is: the movie's own lock is
 * the engine's. */

int64_t InputLog::size() const
{
	std::shared_lock lock(m_);
	return s_ != nullptr ? ce_session_movie_length(s_) : 0;
}

Buttons InputLog::at(int64_t frame) const
{
	std::shared_lock lock(m_);
	if (s_ == nullptr) return {};
	std::vector<uint8_t> states(static_cast<size_t>(ce_session_button_count(s_)));
	ce_session_movie_get(s_, frame, states.data(), nullptr);
	return Buttons::fromStates(states.data(), states.size());
}

void InputLog::read(int64_t first, std::vector<Buttons> &out) const
{
	std::shared_lock lock(m_);
	std::vector<uint8_t> states(s_ != nullptr ? static_cast<size_t>(ce_session_button_count(s_)) : 0);
	for (size_t i = 0; i < out.size(); i++)
	{
		out[i].clear();
		if (s_ == nullptr) continue;
		ce_session_movie_get(s_, first + static_cast<int64_t>(i), states.data(), nullptr);
		out[i] = Buttons::fromStates(states.data(), states.size());
	}
}

bool InputLog::bound() const
{
	std::shared_lock lock(m_);
	return s_ != nullptr;
}

bool InputLog::set(int64_t frame, const Buttons &buttons)
{
	return setRow(frame, buttons, nullptr);
}

void InputLog::resize(int64_t frames)
{
	std::shared_lock lock(m_);
	if (s_ != nullptr) ce_session_movie_resize(s_, frames);
}

bool InputLog::setRow(int64_t frame, const Buttons &buttons, const int32_t *axes)
{
	std::shared_lock lock(m_);
	if (s_ == nullptr) return false;
	const std::vector<uint8_t> states = buttons.states(static_cast<size_t>(ce_session_button_count(s_)));
	if (axes != nullptr) return ce_session_movie_set(s_, frame, states.data(), axes) == 0;
	/* read, then written back with the half kept: one edit at a time, or
	 * another's between the two would be lost */
	std::lock_guard edit(edit_);
	std::vector<int32_t> was(static_cast<size_t>(ce_session_axis_count(s_)));
	ce_session_movie_get(s_, frame, nullptr, was.empty() ? nullptr : was.data());
	return ce_session_movie_set(s_, frame, states.data(), was.empty() ? nullptr : was.data()) == 0;
}

bool InputLog::setRows(int64_t first, const std::vector<Buttons> &buttons, const std::vector<std::vector<int32_t>> &axes)
{
	std::shared_lock lock(m_);
	if (s_ == nullptr || buttons.size() != axes.size()) return false;
	const size_t width = static_cast<size_t>(ce_session_button_count(s_)), axisCount = static_cast<size_t>(ce_session_axis_count(s_));
	/* in pieces of 65,536 frames: one journal write a piece, and the movie's
	 * lock, which the machine waits for before each frame, let go between them */
	constexpr size_t piece = 65536;
	bool ok = true;
	for (size_t from = 0; from < buttons.size(); from += piece)
	{
		const size_t count = std::min(piece, buttons.size() - from);
		const int64_t at = first + static_cast<int64_t>(from);
		std::vector<uint8_t> states(count * width);
		for (size_t i = 0; i < count; i++) buttons[from + i].each([&](size_t b) {
			if (b < width) states[i * width + b] = 1;
		});
		/* the frames read, then written back with their analog values kept
		 * where none were given: one edit at a time, as setRow */
		std::lock_guard edit(edit_);
		std::vector<int32_t> values(count * axisCount);
		for (size_t i = 0; i < count && axisCount > 0; i++)
		{
			const std::vector<int32_t> &given = axes[from + i];
			if (given.size() >= axisCount) std::copy(given.begin(), given.begin() + static_cast<std::ptrdiff_t>(axisCount), values.begin() + static_cast<std::ptrdiff_t>(i * axisCount));
			else ce_session_movie_get(s_, at + static_cast<int64_t>(i), nullptr, values.data() + i * axisCount);
		}
		ok = ce_session_movie_set_range(s_, at, static_cast<int64_t>(count), states.data(), values.empty() ? nullptr : values.data()) == 0 && ok;
	}
	return ok;
}

void InputLog::insert(int64_t frame, int64_t count)
{
	std::unique_lock lock(m_);
	if (s_ == nullptr || frame < 0 || count <= 0) return;
	ce_session_movie_insert(s_, frame, count);
	if (frame < static_cast<int64_t>(lags_.size())) lags_.insert(lags_.begin() + frame, static_cast<size_t>(count), kNotRun);
	if (frame < static_cast<int64_t>(lengths_.size())) lengths_.insert(lengths_.begin() + frame, static_cast<size_t>(count), 0);
	lagsChanged();
	lengthsChanged();
}

void InputLog::remove(int64_t frame, int64_t count)
{
	std::unique_lock lock(m_);
	if (s_ == nullptr || frame < 0 || count <= 0) return;
	ce_session_movie_remove(s_, frame, count);
	if (frame < static_cast<int64_t>(lags_.size()))
		lags_.erase(lags_.begin() + frame, lags_.begin() + std::min<int64_t>(frame + count, static_cast<int64_t>(lags_.size())));
	if (frame < static_cast<int64_t>(lengths_.size()))
		lengths_.erase(lengths_.begin() + frame, lengths_.begin() + std::min<int64_t>(frame + count, static_cast<int64_t>(lengths_.size())));
	lagsChanged();
	lengthsChanged();
}

void InputLog::neutralAxes(int32_t *out) const
{
	std::shared_lock lock(m_);
	if (s_ == nullptr) return;
	for (int64_t i = 0; i < ce_session_axis_count(s_); i++) out[i] = ce_session_axis_neutral(s_, i);
}

void InputLog::countRerecords(bool on)
{
	std::unique_lock lock(m_);
	strokeCounts_ = on;
	if (s_ != nullptr) ce_session_rerecord_counting(s_, strokeCounts_ && movieCounts_ ? 1 : 0);
}

void InputLog::setCountingRerecords(bool on)
{
	std::unique_lock lock(m_);
	movieCounts_ = on;
	if (s_ != nullptr) ce_session_rerecord_counting(s_, strokeCounts_ && movieCounts_ ? 1 : 0);
}

bool InputLog::countingRerecords() const
{
	std::shared_lock lock(m_);
	return movieCounts_;
}

size_t InputLog::axisCount() const
{
	std::shared_lock lock(m_);
	return s_ != nullptr ? static_cast<size_t>(ce_session_axis_count(s_)) : 0;
}

void InputLog::axesAt(int64_t frame, int32_t *out) const
{
	std::shared_lock lock(m_);
	if (s_ != nullptr) ce_session_movie_get(s_, frame, nullptr, out);
}

bool InputLog::setAxesAt(int64_t frame, const int32_t *values)
{
	std::shared_lock lock(m_);
	if (s_ == nullptr) return false;
	std::lock_guard edit(edit_);
	std::vector<uint8_t> states(static_cast<size_t>(ce_session_button_count(s_)));
	ce_session_movie_get(s_, frame, states.data(), nullptr);
	return ce_session_movie_set(s_, frame, states.data(), values) == 0;
}

std::string InputLog::text() const
{
	std::shared_lock lock(m_);
	if (s_ == nullptr) return {};
	uint64_t len = 0;
	const char *t = ce_session_movie_text(s_, &len);
	return std::string(t != nullptr ? t : "", static_cast<size_t>(len));
}

std::string InputLog::key() const
{
	std::shared_lock lock(m_);
	return s_ != nullptr ? std::string(ce_session_movie_key(s_)) : std::string();
}

std::vector<std::string> InputLog::lines(int64_t first, int64_t last) const
{
	std::vector<std::string> out;
	std::shared_lock lock(m_);
	if (s_ == nullptr) return out;
	uint64_t len = 0;
	const char *text = ce_session_movie_lines(s_, first, last, &len);
	for (size_t at = 0; text != nullptr && at < len;)
	{
		const size_t end = std::string_view(text, static_cast<size_t>(len)).find('\n', at);
		if (end == std::string_view::npos) break;
		out.emplace_back(text + at, end - at);
		at = end + 1;
	}
	return out;
}

bool InputLog::ranAt(int64_t frame) const
{
	std::shared_lock lock(m_);
	return frame >= 0 && frame < static_cast<int64_t>(lags_.size()) && lags_[static_cast<size_t>(frame)] != kNotRun;
}

bool InputLog::setLag(int64_t frame, bool lag)
{
	if (frame < 0) return false;
	std::unique_lock lock(m_);
	if (frame >= static_cast<int64_t>(lags_.size()))
	{
		lags_.resize(static_cast<size_t>(frame) + 1, kNotRun);
		if (lags_.size() > lagSums_.size() * kBlock) lagsChanged();
	}
	const uint8_t now = lag ? 1 : 0, was = lags_[static_cast<size_t>(frame)];
	if (was == now) return false;
	lags_[static_cast<size_t>(frame)] = now;
	treeAdd(lagSums_, static_cast<size_t>(frame), lagOf(now) - lagOf(was));
	return true;
}

bool InputLog::forgetLag(int64_t frame)
{
	std::unique_lock lock(m_);
	if (frame < 0 || frame >= static_cast<int64_t>(lags_.size()) || lags_[static_cast<size_t>(frame)] == kNotRun) return false;
	if (lags_[static_cast<size_t>(frame)] == 1) treeAdd(lagSums_, static_cast<size_t>(frame), -1);
	lags_[static_cast<size_t>(frame)] = kNotRun;
	return true;
}

bool InputLog::lagAt(int64_t frame) const
{
	std::shared_lock lock(m_);
	lagReads_++;
	return frame >= 0 && frame < static_cast<int64_t>(lags_.size()) && lags_[static_cast<size_t>(frame)] == 1;
}

bool InputLog::setLength(int64_t frame, int64_t picoseconds)
{
	if (frame < 0) return false;
	std::unique_lock lock(m_);
	if (frame >= static_cast<int64_t>(lengths_.size()))
	{
		lengths_.resize(static_cast<size_t>(frame) + 1, 0);
		if (lengths_.size() > lengthSums_.size() * kBlock) lengthsChanged();
	}
	const int64_t was = lengths_[static_cast<size_t>(frame)];
	if (was == picoseconds) return false;
	lengths_[static_cast<size_t>(frame)] = picoseconds;
	treeAdd(lengthSums_, static_cast<size_t>(frame), lengthOf(picoseconds) - lengthOf(was));
	treeAdd(knownSums_, static_cast<size_t>(frame), knownOf(picoseconds) - knownOf(was));
	return true;
}

int64_t InputLog::lengthAt(int64_t frame) const
{
	std::shared_lock lock(m_);
	return frame >= 0 && frame < static_cast<int64_t>(lengths_.size()) ? lengths_[static_cast<size_t>(frame)] : 0;
}

void InputLog::forgetRuns()
{
	std::unique_lock lock(m_);
	lags_.clear();
	lengths_.clear();
	lagsChanged();
	lengthsChanged();
}

int64_t InputLog::lagsBefore(int64_t frame) const
{
	std::shared_lock lock(m_);
	return frame <= 0 ? 0 : treeSum(lagSums_, lags_, static_cast<size_t>(frame), lagOf);
}

int64_t InputLog::lengthsBefore(int64_t frame, int64_t &known) const
{
	std::shared_lock lock(m_);
	const size_t n = frame <= 0 ? 0 : static_cast<size_t>(frame);
	known = treeSum(knownSums_, lengths_, n, knownOf);
	return treeSum(lengthSums_, lengths_, n, lengthOf);
}

void InputLog::lagsChanged()
{
	treeBuild(lagSums_, lags_, lagOf);
}

void InputLog::lengthsChanged()
{
	treeBuild(lengthSums_, lengths_, lengthOf);
	treeBuild(knownSums_, lengths_, knownOf);
}

void InputLog::bind(ce_session *s)
{
	std::unique_lock lock(m_);
	s_ = s;
	/* a new movie counts its rerecords, as each of Chimera's does */
	strokeCounts_ = movieCounts_ = true;
}

void InputLog::rebind(ce_session *s)
{
	std::unique_lock lock(m_);
	s_ = s;
}

} // namespace chimera::vm
