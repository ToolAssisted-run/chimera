#pragma once
/* What the picture shows when nothing is open, as Chimera's: the Chimera
 * mark, very faint and colourless, glancing about and blinking now and then,
 * its eye following the pointer across the window. It costs nothing while
 * still: a new picture is made only when what would be drawn has changed.
 * The mark's pixels are handed in (the view model reads no image files).
 *
 * Or, as Chimera's "Snowy null core" (Config > Display, Misc), snow: flakes
 * falling over the mark (see fallingSnowWhen below).
 */

#include <cstdint>
#include <functional>
#include <random>
#include <vector>

#include "chimera/vm/view_model.hpp"

namespace chimera::vm {

class IdleEyeViewModel : public ViewModel
{
public:
	explicit IdleEyeViewModel(Dispatcher &dispatcher);

	static constexpr int32_t kWidth = 480, kHeight = 360;

	/* the mark, size by size pixels, 0xAARRGGBB */
	void setMark(int32_t size, const std::vector<uint32_t> &argb);
	/* a sixtieth of a second on; gaze is where the pointer is, -1 hard left
	 * to +1 hard right. True when a new picture was made */
	bool tick(double gaze);

	Picture eye;
	Signal<> eyeChanged;
	/* pictures made so far (a still eye makes none) */
	Property<int64_t> drawn{0};
	/* 1 wide awake, 0 shut */
	float lid() const { return lid_; }

	/* Chimera's Snowy null core, as falling snow over the mark, drawn sixty
	 * times a second: when it falls (0 never, 1 always, 2 the week of
	 * Christmas, days 354 to 360 of the year, December 20th to 26th) and
	 * whether it piles up on top of the eye. The far flakes (the small, dim
	 * ones) fall behind the eye and the near ones in front of it. */
	Property<int64_t> fallingSnowWhen{2};
	Property<bool> fallingSnowPiles{true};
	bool fallingSnowing() const;
	/* the day of the year, 1 for the first of January (the local date at first) */
	std::function<int()> dayOfYear;

private:
	enum class Act { Waiting, Closing, Opening };
	void animate();
	void begin(Act act, int steps);
	void wait();
	bool done() { return ++step_ >= stepsTotal_; }
	float ease() const;
	int breath() const;
	void draw();
	float sample(const std::vector<float> &mask, float x, float y) const;
	int next(int from, int to) { return std::uniform_int_distribution<int>(from, to - 1)(rng_); }

	std::vector<uint32_t> buffer_ = std::vector<uint32_t>(static_cast<size_t>(kWidth) * kHeight, 0);
	std::vector<float> still_, eye_;
	int32_t srcSize_ = 0;
	std::mt19937 rng_{0x0E7E};
	float lid_ = 1.0f, gaze_ = 0.0f, gazeTarget_ = 0.0f;
	int wait_ = 120, step_ = 0, stepsTotal_ = 0;
	Act doing_ = Act::Waiting;
	int64_t frame_ = 0;
	int drawnKey_ = -1;
	/* the falling snow */
	struct Flake { float x, y, radius, speed, sway, phase, rate, alpha; };
	void spawn(Flake &f, bool anywhere);
	void settle(const Flake &f);
	void relax();
	void fall(bool piling);
	void compose(bool piling);
	void findSurface();
	bool christmasWeek() const;
	std::vector<Flake> flakes_;
	/* how much of each pixel the eye covers (0 to 1), the height of the pile
	 * in each column, the snow's own opacity at each pixel, the topmost pixel
	 * of the eye in each column (-1 where it has none), and the picture made */
	std::vector<float> cover_ = std::vector<float>(static_cast<size_t>(kWidth) * kHeight, 0.0f);
	std::vector<float> pile_ = std::vector<float>(kWidth, 0.0f);
	std::vector<float> snowAlpha_ = std::vector<float>(static_cast<size_t>(kWidth) * kHeight, 0.0f);
	std::vector<float> snowBehind_ = std::vector<float>(static_cast<size_t>(kWidth) * kHeight, 0.0f);
	std::vector<int> surface_ = std::vector<int>(kWidth, -1);
	std::vector<uint32_t> out_ = std::vector<uint32_t>(static_cast<size_t>(kWidth) * kHeight, 0);
	std::mt19937 flakeRng_{0x5A0};
	bool wasFalling_ = false, brightEye_ = false;
};

} // namespace chimera::vm
