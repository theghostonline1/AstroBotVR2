# AstroBotVR2 payload (needs the PS5 payload SDK: https://github.com/ps5-payload-dev/sdk)
ifdef PS5_PAYLOAD_SDK
    include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
else
    $(error PS5_PAYLOAD_SDK is undefined)
endif
CFLAGS := -O2 -Wall
LIBS := -lkernel_sys
ifeq ($(RELEASE),1) # make RELEASE=1: no test mode (test.txt, the control port's launch, kill and ps)
CFLAGS += -DRELEASE
else
LIBS += -lSceSystemService -lSceUserService # the launcher, for the control port's launch and kill
endif
SRCS := main.c pt.c prepare.c selfpager.c fself.c rdna2gcn.c
HDRS := pt.h prepare.h selfpager.h fself.h rdna2gcn.h rdna2gcn_tables.h ../common/firmware.h

# always remade: the agent is relinked for the mode asked for on every make
astrobotvr2.elf: $(SRCS) $(HDRS) ../agent/build/agent.elf FORCE
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LIBS)

../agent/build/agent.elf: FORCE
	$(MAKE) -C ../agent RELEASE=$(RELEASE)

FORCE:

clean:
	rm -f astrobotvr2.elf
