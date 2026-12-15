CC ?= cc
CFLAGS ?= -O2
CFLAGS += -std=gnu17 -Wall -Wextra -Werror

TARGET := gdrom-aica-test
DESTINATION_TARGET := gdrom-destination-test
LOAD_TARGET := gdrom-owned-load-test
RESERVATION_TARGET := gdrom-wave-reservation-test
HARDWARE := ../../kernel/arch/dreamcast/hardware
SOUND := ../../kernel/arch/dreamcast/sound

.PHONY: all test clean
all: test

$(TARGET): test.c $(HARDWARE)/gdrom_aica_poll.h
	$(CC) $(CFLAGS) -I$(HARDWARE) -o $@ $<

$(DESTINATION_TARGET): destination.c $(HARDWARE)/gdrom_dma_destination.h $(HARDWARE)/dma_memory.h
	$(CC) $(CFLAGS) -I$(HARDWARE) -o $@ $<

$(LOAD_TARGET): owned.c $(HARDWARE)/gdrom_aica_load.inc
	$(CC) $(CFLAGS) -I$(HARDWARE) -o $@ $<

$(RESERVATION_TARGET): reservation.c $(HARDWARE)/gdrom_aica_reservation.inc $(SOUND)/snd_mem_reservation.h
	$(CC) $(CFLAGS) -I$(HARDWARE) -I$(SOUND) -o $@ $<

test: $(TARGET) $(DESTINATION_TARGET) $(LOAD_TARGET) $(RESERVATION_TARGET)
	./$(TARGET)
	./$(DESTINATION_TARGET)
	./$(LOAD_TARGET)
	./$(RESERVATION_TARGET)

clean:
	$(RM) $(TARGET) $(DESTINATION_TARGET) $(LOAD_TARGET) $(RESERVATION_TARGET)
