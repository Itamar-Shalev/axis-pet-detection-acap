PROG = pet_detection
OBJ = main.o detector.o runtime.o http.o events.o camera.o
PKGS = vdostream liblarod axevent glib-2.0 gio-2.0 fcgi

CPPFLAGS += $(shell pkg-config --cflags $(PKGS))
# Suppress the SDK debug paths before linking so temp directories do not change the build ID.
CXXFLAGS += -g0 -std=c++17 -Wall -Wextra -Wformat=2 -pthread -O2
LDLIBS += $(shell pkg-config --libs $(PKGS)) -pthread -lm

.PHONY: all clean
all: $(PROG)

$(PROG): $(OBJ)
	$(CXX) $^ $(LDFLAGS) $(LDLIBS) -o $@
	$(STRIP) --strip-unneeded $@

%.o: %.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

-include $(OBJ:.o=.d)
clean:
	rm -f $(PROG) $(OBJ) $(OBJ:.o=.d)
