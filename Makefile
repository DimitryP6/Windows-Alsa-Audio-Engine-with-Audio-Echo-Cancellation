# Build on the board, where libtinyalsa_t1 and libsndfile are installed
TARGET  = karaoke_app
SOURCES = main.cpp engine.cpp karaoke_engine.cpp aec.cpp freq_shifter.cpp wav_io.cpp \
          cli.cpp control.cpp agm_backend.cpp hw_mixer.cpp agm_mixer.cpp
HEADERS = $(wildcard *.h)

CXXFLAGS = -std=c++20 -Wall -O3 -ffast-math
LDLIBS   = -ltinyalsa_t1 -lexpat -lsndfile -pthread

$(TARGET): $(SOURCES) $(HEADERS)
	$(CXX) $(CXXFLAGS) $(SOURCES) $(LDLIBS) -o $@

clean:
	rm -f $(TARGET)

.PHONY: clean
