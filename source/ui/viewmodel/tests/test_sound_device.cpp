/* Chimera's sound output when its device is lost (issue 718, found on the
 * way): the sound must come back without Chimera being started again.
 *
 * The device is OpenAL Soft's wave writer, writing into a named pipe that
 * this test reads. When the test closes its end, the writer's next write
 * fails, and OpenAL Soft marks the device as no longer connected and stops
 * its sources. That is the same path a real device takes when it goes
 * (handleDisconnect). The test then opens the pipe again, keeps playing
 * frames as the machine does, and checks that sound arrives through the
 * pipe again. That can only happen when a device has been opened anew.
 *
 * What it proves: OpenAL Soft's own "device lost" state, as Chimera's sound
 * output sees it, is noticed and followed by a working device. What it does
 * not prove: a lost device on Windows (WASAPI), macOS (CoreAudio) or Linux
 * (PipeWire, PulseAudio, ALSA), a device that comes back under another name,
 * or what a person hears. Named pipes are not on Windows: there it is
 * skipped. */
#include "chimera/vm/sound.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

int main()
{
#ifdef _WIN32
	std::printf("SKIP: no named pipes on Windows\n");
	return 77;
#else
	/* a write into a pipe nobody reads fails with EPIPE, not a signal */
	std::signal(SIGPIPE, SIG_IGN);
	char dirTemplate[] = "/tmp/chimera-sound-device-XXXXXX";
	const char *dir = mkdtemp(dirTemplate);
	if (dir == nullptr) { std::printf("FAIL: no folder\n"); return 1; }
	const std::string pipe = std::string(dir) + "/speakers", conf = std::string(dir) + "/alsoft.conf";
	if (mkfifo(pipe.c_str(), 0600) != 0) { std::printf("FAIL: no pipe\n"); return 1; }
	if (FILE *f = std::fopen(conf.c_str(), "w"))
	{
		std::fprintf(f, "[general]\ndrivers=wave\n[wave]\nfile=%s\n", pipe.c_str());
		std::fclose(f);
	}
	/* read by OpenAL Soft when it first starts, below */
	setenv("ALSOFT_CONF", conf.c_str(), 1);
	setenv("ALSOFT_DRIVERS", "wave", 1);

	/* the speakers: the pipe read as long as `listening`, what arrives counted */
	std::atomic<bool> listening{true};
	std::atomic<long long> heard{0};
	auto listen = [&](int fd) {
		std::vector<char> buf(65536);
		while (listening.load())
		{
			const ssize_t n = read(fd, buf.data(), buf.size());
			if (n > 0) heard += n;
			else std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		close(fd);
	};
	/* opened before the sound output, which waits for a reader when it opens the pipe */
	const int first = open(pipe.c_str(), O_RDONLY | O_NONBLOCK);
	if (first < 0) { std::printf("FAIL: the pipe would not open\n"); return 1; }
	std::thread speakers(listen, first);

	chimera::vm::Sound sound("", 100);
	if (!sound.available())
	{
		listening = false;
		speakers.join();
		std::printf("SKIP: no sound output: %s\n", sound.problem().c_str());
		return 77;
	}
	/* a frame's tone, played at the machine's rate */
	std::vector<int16_t> frame(735 * 2);
	double phase = 0;
	auto playFor = [&](int ms) {
		const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
		while (std::chrono::steady_clock::now() < end)
		{
			for (size_t i = 0; i < frame.size(); i += 2)
			{
				frame[i] = frame[i + 1] = static_cast<int16_t>(8000 * std::sin(phase));
				phase += 2 * 3.14159265358979 * 440 / 44100;
			}
			sound.play(frame.data(), 735, 100);
			std::this_thread::sleep_for(std::chrono::milliseconds(16));
		}
	};
	int failures = 0;
	playFor(500);
	const long long before = heard.load();
	std::printf("heard before the device was lost: %lld bytes\n", before);
	if (before < 50000) { std::printf("FAIL: no sound reached the pipe\n"); failures++; }

	/* the speakers go: the reading end closed, the writer fails and OpenAL Soft says the device is lost */
	listening = false;
	speakers.join();
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	/* the speakers back: a new reading end; the old device still holds the writing end, and a device
	 * opened anew finds a reader at once */
	const int second = open(pipe.c_str(), O_RDONLY | O_NONBLOCK);
	if (second < 0) { std::printf("FAIL: the pipe would not open again\n"); return 1; }
	heard = 0;
	listening = true;
	std::thread again(listen, second);
	playFor(1000);
	const long long after = heard.load();
	listening = false;
	again.join();
	std::printf("heard after it was lost: %lld bytes\n", after);
	if (after < 50000) { std::printf("FAIL: the sound did not come back\n"); failures++; }

	unlink(pipe.c_str());
	unlink(conf.c_str());
	rmdir(dir);
	std::printf("%d failed\n", failures);
	return failures == 0 ? 0 : 1;
#endif
}
