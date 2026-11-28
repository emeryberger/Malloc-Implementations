phk:
	clang -g -fPIC -pipe -O3 -march=native -finline-limit=5000 -fkeep-inline-functions -finline-functions -ffast-math -DNDEBUG  -UDEBUG -D_REENTRANT=1 -c ottomalloc_linux.c
	clang++ -g -fPIC -pipe -O3 -march=native -finline-limit=5000 -fkeep-inline-functions -finline-functions -ffast-math -DNDEBUG  -UDEBUG -D_REENTRANT=1 -I../../heaplayers -I../../heaplayers/util -shared -D'CUSTOM_PREFIX(x)=otto_##x' ottomalloc_linux.o  -o libottomalloc.so -ldl 

phk_objs:
	clang -O3 -march=native -finline-functions -fkeep-inline-functions -ffast-math -fomit-frame-pointer -pipe -DNDEBUG -UDEBUG -c phkmalloc_linux.c
	clang++ -O3 -march=native -finline-functions -fkeep-inline-functions -ffast-math -fomit-frame-pointer -pipe -DNDEBUG -UDEBUG -I../../heaplayers -c libphkmalloc.cpp
	clang++ -O3 -march=native -finline-functions -fkeep-inline-functions -ffast-math -fomit-frame-pointer -pipe -DNDEBUG -UDEBUG -shared libphkmalloc.o phkmalloc_linux.o -o libphkmalloc.so

