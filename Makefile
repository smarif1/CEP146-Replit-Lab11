# Makefile for expense_splitter
#
# Usage:
#   make          - compile the program (produces ./expense_splitter)
#   make clean    - remove the compiled binary

CC      = gcc
CFLAGS  = -Wall -Wextra -Wpedantic -std=c11 -o expense_splitter
LDFLAGS = -lm

TARGET  = expense_splitter
SRC     = expense_splitter.c

# Default target: compile the program
all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) $(SRC) $(LDFLAGS)
	@echo "Build successful. Run with: ./$(TARGET)"

# Remove compiled binary
clean:
	rm -f $(TARGET)

.PHONY: all clean
