# Build on the board, where libtinyalsa_t1 and libsndfile are installed
TARGET  = 0_file_player
SOURCES = main.cpp engine.cpp file_player_engine.cpp cli.cpp control.cpp \
          hw_mixer.cpp agm_mixer.cpp
HEADERS = $(wildcard *.h)

CXXFLAGS = -std=c++20 -Wall
LDLIBS   = -ltinyalsa_t1 -lexpat -lsndfile -pthread

$(TARGET): $(SOURCES) $(HEADERS)
	$(CXX) $(CXXFLAGS) $(SOURCES) $(LDLIBS) -o $@

clean:
	rm -f $(TARGET)

.PHONY: clean
