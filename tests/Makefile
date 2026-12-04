CFLAGS = -Wall -Wextra -g -I../core
SRC = test_main.c mock_card.c ../core/legic_rf.c ../core/legic_prng.c ../core/legic_crc.c
DUMPS ?= $(wildcard /home/jpk/workspace/nfc/dumps/hf-legic-*.bin)

test: $(SRC)
	$(CC) $(CFLAGS) $(SRC) -o $@
	./$@ $(DUMPS)

clean:
	rm -f test
