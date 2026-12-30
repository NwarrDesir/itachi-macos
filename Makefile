CXX := xcrun clang++
FLAGS := -std=c++20 -arch arm64 -O2
FRAMEWORKS := -framework AppKit -framework AVFoundation -framework AVFAudio \
              -framework CoreGraphics -framework GameController -framework Metal \
              -framework Network -framework QuartzCore -framework Security
HOST := Sources/Runtime/AppleHost.mm Sources/Runtime/AppleAudio.mm \
        Sources/Online/Online.cpp Sources/Online/Lobby.mm \
        Sources/Online/Transport.mm Sources/Online/Session.mm
HEADERS := $(wildcard Sources/Online/*.h Sources/Online/*.inl Sources/Runtime/*.h Sources/Metal/*.h)

.PHONY: app test test-metal clean
export ISO

app:
	@python3 -B scripts/build.py

test: build/tests/audio build/tests/duel build/tests/menu build/tests/clock
	build/tests/audio
	build/tests/duel
	build/tests/menu
	build/tests/clock
	python3 -B Tests/Server.py

test-metal: build/tests/metal
	build/tests/metal

build/tests:
	mkdir -p $@

build/tests/duel: Tests/Duel.cpp Sources/Online/Duel.h | build/tests
	$(CXX) $(FLAGS) $< -o $@

build/tests/audio: Tests/Audio.cpp Sources/Runtime/AudioStream.h | build/tests
	$(CXX) $(FLAGS) $< -o $@

build/tests/clock: Tests/Clock.cpp Sources/Runtime/PalPresentationClock.h Sources/Runtime/PalFrameQueue.h Sources/Metal/MetalSurface.h | build/tests
	$(CXX) $(FLAGS) $< -o $@

build/tests/menu: Tests/Lobby.mm $(HOST) $(HEADERS) | build/tests
	$(CXX) $(FLAGS) -DITACHI_STANDALONE -fobjc-arc -ISources/Metal $< $(HOST) $(FRAMEWORKS) -o $@

build/tests/metal: Tests/Metal.mm | build/tests
	$(CXX) $(FLAGS) -fobjc-arc $< -framework Metal -framework Foundation -o $@

clean:
	rm -rf build/tests build/cmake build/native build/game build/tools build/deps build/recompile.log
