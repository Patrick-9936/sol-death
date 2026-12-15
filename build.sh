set -eu
cc -O3 -ffast-math -pthread -DW=${W:-1280} -DH=${H:-720} -DFPS=${FPS:-30} \
   -DNFRAMES=${NFRAMES:-1440} -DNTHREADS=${NTHREADS:-4} \
   render.c -lx264 -lm -o sun
