/* Exercise GPU backing with a regular file in place of a host resource. */
#include "../viogpu.c"

void
gpu(void)
{
	Vgpu g;
	Gctx c;
	Gres *r;
	u32int p[14] = {0x101, 0, 0, 0, 0, 0, 1, 2, 4, 4};
	uchar data[64], buf[64];
	char path[64];
	int i, nr;

	memset(&g,0,sizeof g);
	/* Removing one resource must leave a colliding ID reachable. */
	assert(control(&g,(uchar*)p,40,nil,&nr) == Ok);
	p[6] = 257;
	assert(control(&g,(uchar*)p,40,nil,&nr) == Ok);
	p[0] = 0x102;
	p[6] = 1;
	assert(control(&g,(uchar*)p,32,nil,&nr) == Ok);
	assert(control(&g,(uchar*)p,32,nil,&nr) == Badresource);
	r = *reslink(&g,257);
	assert(r != nil);
	snprint(path,sizeof path,"/tmp/vmx-gpu.%d",getpid());
	r->fd = create(path,ORDWR|ORCLOSE,0600);
	c.ctl = open("/dev/null",OWRITE);
	assert(r->fd >= 0 && c.ctl >= 0);
	r->owner = &c;
	r->backing = sizeof data;
	r->nmem = 2;
	r->mem = emalloc(2*sizeof(Gmem));
	r->mem[0] = (Gmem){data+32,32};
	r->mem[1] = (Gmem){data,32};
	for(i=0; i<sizeof data; i++)
		data[i] = i+1;
	memset(buf,0,sizeof buf);
	assert(pwrite(r->fd,buf,sizeof buf,0) == sizeof buf);

	/* A 2x2 box at (1,1) spans bytes [20,44) across both entries. */
	p[0] = 0x105;
	p[6] = p[7] = 1;
	p[8] = p[9] = 2;
	p[10] = 20;
	p[12] = 257;
	assert(control(&g,(uchar*)p,sizeof p,nil,&nr) == Ok);
	assert(pread(r->fd,buf,sizeof buf,0) == sizeof buf);
	for(i=0; i<sizeof buf; i++)
		assert(buf[i] == (i >= 20 && i < 44 ? data[i^32] : 0));
	p[10] = 41;
	assert(control(&g,(uchar*)p,sizeof p,nil,&nr) == Err);
	close(c.ctl);
	close(r->fd);
	p[0] = 0x102;
	p[6] = 257;
	assert(control(&g,(uchar*)p,32,nil,&nr) == Ok);
	print("PASS: VirtIO GPU resource IDs, partial uploads and backing bounds\n");
}
