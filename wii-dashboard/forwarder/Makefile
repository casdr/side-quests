# Channel forwarder. Build with ../build.sh forwarder (Docker).
include $(DEVKITPPC)/wii_rules

# Linked at the default address; see forwarder.c for how it loads the app.
CFLAGS	= -O2 -Wall $(MACHDEP) -I$(LIBOGC_INC)
LDFLAGS	= $(MACHDEP) -Wl,-Map,forwarder.map

forwarder.dol: forwarder.elf
forwarder.elf: forwarder.c
	$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS) -L$(LIBOGC_LIB) -lfat -logc

clean:
	rm -f forwarder.elf forwarder.dol forwarder.map
