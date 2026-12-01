# Kalkylark 1990 - POSIX make
#
# The program of ../1989, plus minimal recalculation: a dependency graph
# kept between recalcs, so an edit computes only what it reaches.
# Compare the two with
#
#     diff -u ../1989/sheet.c sheet.c
#
#   make            build ./kalkylark
#   make check      unit tests + load every example sheet

CC       = cc
CFLAGS   = -std=c99 -pedantic -Wall -Wextra -O2
LDLIBS   = -lm

CORE   = sheet.o formula.o storage.o
OBJS   = main.o term.o theme.o ui.o $(CORE)

kalkylark: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS) $(LDLIBS)

test_core: test_core.o $(CORE)
	$(CC) $(CFLAGS) -o $@ test_core.o $(CORE) $(LDFLAGS) $(LDLIBS)

check: test_core
	./test_core examples/*.kalk

main.o:      main.c term.h theme.h ui.h
term.o:      term.c term.h
theme.o:     theme.c theme.h term.h
sheet.o:     sheet.c sheet.h formula.h
formula.o:   formula.c formula.h sheet.h
storage.o:   storage.c sheet.h
ui.o:        ui.c ui.h sheet.h term.h theme.h
test_core.o: test_core.c sheet.h formula.h

clean:
	rm -f kalkylark test_core $(OBJS) test_core.o

.PHONY: check clean
