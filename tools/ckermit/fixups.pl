# Workarounds for Open Watcom language extensions in the C-Kermit SOURCES
# (W#), applied by build-ckermit.sh (our headers) and sweep.sh (Watcom's).
# Every minic-gap rule (G#) was removed by item 2.  Rules that only matched
# text coming from Watcom's own headers (W1 __int64, W2 __based alloca, W4
# `seg :> off`) moved into sweep.sh with item 3.
# W3 __interrupt: on a definition it is minic's __attribute__((interrupt)); in
# a cast it says nothing we need.
s/^void __interrupt __far\s*$/void __far __attribute__((interrupt))\n/;
s/\b__interrupt\b//g;
# W5 Watcom's XI records: the startup code runs the functions they name before
# main().  Strip the segment, and list the records in a table at the end of
# the module, which minic/dos/ckermit/libc/ck_main.c walks.  One module may
# have records.  CK_XI=1 asks for the table even if there are none.
push @xi, $1 if s/__based\(__segname\("XI"\)\)\s*(\w+)/$1/;
END {
	print "\nvoid *ck_xi[] = { ", (map { "(void *)&$_, " } @xi), "0 };\n"
		if @xi || $ENV{CK_XI};
}
