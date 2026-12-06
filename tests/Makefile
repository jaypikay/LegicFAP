CFLAGS = -Wall -Wextra -g -I../core -DREF_DUMP='"$(REF_DUMP)"'
SRC = test_main.c test_wave.c test_tag.c test_nfc.c mock_card.c ../core/legic_tag.c ../core/legic_wave.c ../core/legic_rf.c ../core/legic_prng.c ../core/legic_crc.c ../core/legic_nfc.c
DUMP_DIR ?= /home/jpk/workspace/nfc/dumps
REF_DUMP ?= $(DUMP_DIR)/hf-legic-7919687D-dump.bin
DUMPS ?= $(wildcard $(DUMP_DIR)/hf-legic-*.bin)

test: $(SRC) Makefile
	$(CC) $(CFLAGS) $(SRC) -o $@
	./$@ $(DUMPS)

clean:
	rm -f test
