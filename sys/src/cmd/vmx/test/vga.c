/* Exercise presentation without starting a window or a draw process. */
#include "../vga.c"

void
scanout(void)
{
	Rectangle view;
	uchar *p;
	u32int want[] = {
		0, 1, 2, 0,
		0, 3, 4, 0,
		5, 0, 0, 0,
	};

	view = Rect(7, 9, 11, 12);
	maxw = Dx(view);
	maxh = Dy(view);
	drawch = chancreate(sizeof(ulong), 1);
	p = emalloc(sizeof want);
	p = vgapresent(p, view, view);
	gpudamage = ZR;

	/* Two packed updates arrive before the display process runs. */
	PUT32(p, 0, 1);
	PUT32(p, 4, 2);
	PUT32(p, 8, 3);
	PUT32(p, 12, 4);
	p = vgapresent(p, view, Rect(8, 9, 10, 11));
	PUT32(p, 0, 5);
	p = vgapresent(p, view, Rect(7, 11, 8, 12));
	assert(eqrect(gpudamage, Rect(0, 0, 3, 3)));
	assert(memcmp(gpufb, want, sizeof want) == 0);

	view = Rect(0, 0, 2, 2);
	memset(p, 0, sizeof want);
	p = vgapresent(p, view, view);
	assert(eqrect(gpudamage, view));
	assert(memcmp(p, want, sizeof want) == 0);
	print("PASS: packed GPU updates, cropped scanout and buffer exchange\n");
}
