CXXFLAGS = -std=c++17 -O3 -march=native -Wall -Wextra -pthread

build/kl: src/main.cpp src/model.hpp src/kl.hpp | build
	$(CXX) $(CXXFLAGS) -o $@ src/main.cpp

build/test: tests/test.cpp src/model.hpp src/kl.hpp | build
	$(CXX) $(CXXFLAGS) -o $@ tests/test.cpp

test: build/test
	./build/test
	python3 tests/test_regret.py
	python3 tests/test_zmk.py
	python3 tests/test_corpus.py
	python3 tests/test_langmap.py
	! command -v archmap >/dev/null || archmap check .

build:
	mkdir -p build

.PHONY: test
