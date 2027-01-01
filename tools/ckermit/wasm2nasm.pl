# Translate C-Kermit's interrupt handler, ckvisr.asm, from wasm to nasm.
#   perl wasm2nasm.pl ckvisr.asm > ckvisr.nasm.asm
# Only what that file uses is handled; nasm rejects anything left over.
# Every variable is addressed `wrt DGROUP`, so that omf_link.py reports one
# that is not there.  The entry point loses Watcom's trailing underscore.
use strict;
use warnings;

print "cpu 8086\nbits 16\ngroup DGROUP _DATA _BSS\n",
	"segment _BSS class=BSS align=2 use16\n";
while (<>) {
	s/[\r\032]//g;
	s/;.*//;
	s/\s+$//;
	next if /^\s*$/ || /^\s*(\.8086|ASSUME\b)/i;
	next if /^DGROUP\s+GROUP\b/;
	next if /^\w+\s+ENDS$/ || /^\w+\s+ENDP$/ || /^\s*END$/;
	if (/^(\w+)\s+SEGMENT\b.*'(\w+)'/) {
		next if $1 =~ /^(CONST2?|_BSS)$/;	# empty here
		print "segment $1 class=$2 align=2 use16\n";
		next;
	}
	if (/^\s*EXTRN\s+(\w+)\s*:/) { print "extern $1\n"; next; }
	if (/^\s*PUBLIC\s+(\w+)/) {
		my $n = $1;
		$n =~ s/^(\w+)_$/_$1/;
		print "global $n\n";
		next;
	}
	if (/^(\w+)_\s+PROC\b/) { print "_$1:\n"; next; }
	if (/^\s*IFNDEF\s+(\w+)/) { print "%ifndef $1\n"; next; }
	if (/^\s*ENDIF/) { print "%endif\n"; next; }
	if (!/^_\w+\s+DW\b/) {
		s/\b(byte|word) ptr\b/$1/g;
		s/es:\[([^\]]+)\]/[es:$1]/g;
		s/(?<![\w\[])(_v9k_\w+)\[bx\]/[$1 + bx wrt DGROUP]/g;
		s/(?<![\w\[])(_v9k_\w+(?:\+2)?)(?!\w| \+ bx)/[$1 wrt DGROUP]/g;
	}
	print "$_\n";
}
