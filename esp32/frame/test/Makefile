# Builds the frame's logic for this computer, for test_frame.py. Needs mbed TLS 2.28 (the version in ESP-IDF 4.4),
# ArduinoJson 7 and miniz checked out next to each other in DEPS:
#   git clone -b v2.28.8 https://github.com/Mbed-TLS/mbedtls   (then cmake and make mbedcrypto in mbedtls/build)
#   git clone -b v7.2.1 https://github.com/bblanchon/ArduinoJson
#   git clone -b 3.0.2 https://github.com/richgel999/miniz
DEPS ?= /tmp/deps
OUT ?= /tmp/inkyframe-bridge
CORE = ../src/core/notice.cpp ../src/core/overlay.cpp ../src/core/service.cpp ../src/core/store.cpp ../src/core/rotator.cpp ../src/core/photo.cpp ../src/core/crypto.cpp
FLAGS = -std=c++17 -O1 -g -Wall -Wno-unused-result -Wno-maybe-uninitialized -fsanitize=address,undefined \
	-I$(DEPS)/mbedtls/include -I$(DEPS)/ArduinoJson/src -I$(DEPS)/miniz -I$(OUT)-inc

$(OUT): bridge.cpp $(CORE) ../src/core/*.h ../src/notices.h
	mkdir -p $(OUT)-inc && echo '#define MINIZ_EXPORT' > $(OUT)-inc/miniz_export.h
	cc -c -O1 -I$(DEPS)/miniz -I$(OUT)-inc $(DEPS)/miniz/miniz_tinfl.c -o $(OUT)-tinfl.o
	c++ $(FLAGS) bridge.cpp $(CORE) $(OUT)-tinfl.o $(DEPS)/mbedtls/build/library/libmbedcrypto.a -o $(OUT)
