CC	   ?= cc
CFLAGS ?= -Wall -Wextra -pedantic -std=c99
TARGET := kilo
SRC	   := kilo.c

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) $(SRC) -o $(TARGET)

clean:
	rm -f $(TARGET)

run: clean $(TARGET)
	./$(TARGET)
