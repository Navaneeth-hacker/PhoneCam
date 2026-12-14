CXX ?= g++
WINDRES ?= windres
CXXFLAGS ?= -O2 -Wall -Wextra -std=c++17
STATIC_FLAGS = -static -static-libgcc -static-libstdc++

all: PhoneCamFilter.dll phonecam-receiver.exe phonecam-service.exe

PhoneCamFilter.dll: PhoneCamFilter.cpp PhoneCamFilter.def phonecam_shm.h
	$(CXX) $(CXXFLAGS) -fno-exceptions -fno-rtti -shared -o $@ PhoneCamFilter.cpp PhoneCamFilter.def $(STATIC_FLAGS) -lole32 -loleaut32 -lstrmiids -luuid -ladvapi32

phonecam-receiver.exe: phonecam-receiver.cpp phonecam_shm.h
	$(CXX) $(CXXFLAGS) -o $@ phonecam-receiver.cpp $(STATIC_FLAGS) -lws2_32 -ladvapi32

PhoneCamService.res: PhoneCamService.rc
	$(WINDRES) $< -O coff -o $@

phonecam-service.exe: phonecam-service.cpp PhoneCamService.res
	$(CXX) $(CXXFLAGS) -mwindows -o $@ phonecam-service.cpp PhoneCamService.res $(STATIC_FLAGS) -ladvapi32

clean:
	rm -f PhoneCamFilter.dll phonecam-receiver.exe phonecam-service.exe PhoneCamService.res

.PHONY: all clean
