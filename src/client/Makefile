CC = gcc
CFLAGS = -Wall -Wextra -O2

TARGET = temp_client

.PHONY: all clean

all: $(TARGET)

$(TARGET): temp_client.c ../module/temp_sensor_ioctl.h
	$(CC) $(CFLAGS) temp_client.c -o $(TARGET)

clean:
	rm -f $(TARGET)
