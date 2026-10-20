# AstroBotVR2 payload (needs the PS5 payload SDK: https://github.com/ps5-payload-dev/sdk)
ifdef PS5_PAYLOAD_SDK
    include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
else
    $(error PS5_PAYLOAD_SDK is undefined)
endif
CFLAGS := -O2 -Wall
SRCS := main.c pt.c prepare.c selfpager.c fself.c rdna2gcn.c
HDRS := pt.h prepare.h selfpager.h fself.h rdna2gcn.h rdna2gcn_tables.h ../common/firmware.h

astrobotvr2.elf: $(SRCS) $(HDRS) ../agent/build/agent.elf
	$(CC) $(CFLAGS) -o $@ $(SRCS) -lkernel_sys

../agent/build/agent.elf: FORCE
	$(MAKE) -C ../agent

FORCE:

clean:
	rm -f astrobotvr2.elf
