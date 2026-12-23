FQBN  = esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc,FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB
PORT ?= $(firstword $(wildcard /dev/cu.usbmodem*))
EX    = waveshare-v4/examples/arduino
# libraries/ links to Waveshare's libs; LVGL uses our own lv_conf.h (LVGL heap in PSRAM)
LIBS  = libraries
LVCONF = -DLV_CONF_PATH=$(CURDIR)/libraries/lv_conf.h
FLAGS = --build-property "compiler.c.extra_flags=$(LVCONF)" --build-property "compiler.cpp.extra_flags=$(LVCONF)"
# Default: our dashboard. Or e.g. make upload SKETCH=$(EX)/01_HelloWorld
SKETCH ?= dashboard

build:   ; arduino-cli compile --fqbn "$(FQBN)" --libraries $(LIBS) $(FLAGS) $(SKETCH)
clean:   ; arduino-cli compile --clean --fqbn "$(FQBN)" --libraries $(LIBS) $(FLAGS) $(SKETCH)
upload:  ; arduino-cli upload  --fqbn "$(FQBN)" -p $(PORT) $(SKETCH)
monitor: ; arduino-cli monitor -p $(PORT) -c baudrate=115200

# Once after cloning: Waveshare's examples and libraries, in the version this was built with
WS_COMMIT = 390aaba10e80f1ef08506cb8d7db5e41cea09273
setup:
	test -d waveshare-v4 || git clone https://github.com/waveshareteam/ESP32-S3-Touch-LCD-4 waveshare-v4
	git -C waveshare-v4 checkout -q $(WS_COMMIT)
	test -f dashboard/config.h || cp dashboard/config.example.h dashboard/config.h
	test -f mac/config.json || cp mac/config.example.json mac/config.json
	test -f dashboard/secrets.h || cp dashboard/secrets.example.h dashboard/secrets.h
# A club logo for the football page: make logo IMG=~/Downloads/club.png
logo:    ; swiftc -o /tmp/make_logo tools/make_logo.swift && /tmp/make_logo "$(IMG)" dashboard/team_logo.h
# Tiny emblems for all clubs of the leagues in dashboard/config.h
emblems: ; swiftc -o /tmp/make_emblems tools/make_emblems.swift && /tmp/make_emblems dashboard/config.h dashboard/emblems.h
.PHONY: emblems logo build clean upload monitor setup
