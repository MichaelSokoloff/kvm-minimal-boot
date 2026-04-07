CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -std=c99 -D_GNU_SOURCE
LDFLAGS ?=
TARGET  := kvm-minimal
SRC     := src/main.c

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

clean:
	rm -f $(TARGET) *.o

# Запуск требует прав на /dev/kvm
run: $(TARGET)
	sudo ./$(TARGET)
