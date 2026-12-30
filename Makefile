# Convenience wrapper for Linux/macOS; Windows uses CMake directly.
all:
	cmake -S . -B build/cli -DCMAKE_BUILD_TYPE=Release
	cmake --build build/cli -j
	cp build/cli/pandaco build/pandaco
clean:
	rm -rf build/cli build/pandaco
