/**
 * Author: Ethan Zimmer
 * Brief: https://users.cs.fiu.edu/~cpoellab/teaching/cop4610_fall22/project3.html
 * Compile: make
 * Run: ./mandel -x -0.749 -y 0.1353 -w 15
 *		ffmpeg -framerate 24 -i output/%04d.jpg -c:v libx264 -pix_fmt yuv420p output.mp4 -y
 */


#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <wait.h>
#include <math.h>
#include <semaphore.h>
#include <pthread.h>
#include "jpegrw.h"
#include "mandel.h"

#define FRAMES 200
#define SCALE_START 5
#define SCALE_END 0.0005
#define MAX_PATH 30

// Defaults
static double	x_center = 0;
static double	y_center = 0;
static int		image_width = 1000;
static int		image_height = 1000;
static int		max_iter = 100;
static int	    num_workers = 10;
static int		num_threads = 10;

// Pipes
static int p2c[2], c2p[2];

// Multithreading
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static int next_row = 0;



static void parse_commands( int argc, char *argv[] )
{
	char c;
	while((c = getopt(argc,argv,"w:t:x:y:s:W:H:m:h"))!=-1) {
		switch(c)
		{
		case 'w':
			num_workers = atoi(optarg);
			break;
		case 't':
			num_threads = atoi(optarg);
			break;
		case 'x':
			x_center = atof(optarg);
			break;
		case 'y':
			y_center = atof(optarg);
			break;
		case 'W':
			image_width = atoi(optarg);
			break;
		case 'H':
			image_height = atoi(optarg);
			break;
		case 'm':
			max_iter = atoi(optarg);
			break;
		case 'h':
			show_help();
			exit(1);
			break;
		default:
			break;
		}
	}
}


static void init_pipes()
{
	if (pipe(p2c) < 0 || pipe(c2p) < 0) {
		perror("Pipe failed\n");
		exit(1);
	}
}


int main( int argc, char *argv[] )
{
	// Parse commands
	parse_commands(argc, argv);

	// Create pipes
	init_pipes();

	// Distribute load
	for (int i = 0; i < num_workers; i++)
	{
		const int pid = fork();

		if (pid < 0)
		{
			printf("Failed to fork\n");
			exit(1);
		}
		if (pid == 0)
		{
			handle_worker(i);
		}
	}

	// Close parent to child read
	close(p2c[0]);
	// Close child to parent write
	close(c2p[1]);

	int task = 0;
	do {
		write( p2c[1], &task, sizeof(task) );
	} while( read( c2p[0], &task, sizeof(task) ) == sizeof(task) && task < FRAMES );

	// Close parent to child write
	close(p2c[1]);
	// Close child to parent read
	close(c2p[0]);

	for ( int i = 0; i < num_workers; i++ )
	{
		wait( NULL );
	}

	return 0;
}


void handle_worker( const int worker_id )
{
	// Close parent to child write
	close(p2c[1]);
	// Close child to parent read
	close(c2p[0]);

	// Create raw image
	imgRawImage* img = initRawImage(image_width,image_height);

	int task = 0;
	while( read( p2c[0], &task, sizeof(task) ) == sizeof(task) )
	{
		// Increment and write task back through pipe
		task++;
		write( c2p[1], &task, sizeof task );

		// Determine file out path
		char outfile[MAX_PATH];
		sprintf(outfile, "output/%04d.jpg", task);

		// Calculate progress
		const float progress = (float) task / (FRAMES - 1);

		// Calculate scale for zoom
		const double x_scale = SCALE_START * pow(SCALE_END / SCALE_START, progress);
		const double y_scale = x_scale / image_width * image_height;

		// Display the configuration of the image.
		printf(
			"mandel %d: x=%lf y=%lf x_scale=%lf y_scale=%1f max=%d outfile=%s\n",
			task,
			x_center,
			y_center,
			x_scale,
			y_scale,
			max_iter,
			outfile
		);

		// Fill image with black
		setImageCOLOR(img,0);

		// Compute the Mandelbrot image
		compute_image(img,
			x_center - x_scale / 2,
			x_center + x_scale / 2,
			y_center - y_scale / 2,
			y_center + y_scale / 2
		);

		// Save the image in the stated file.
		storeJpegImageFile(img, outfile);
	}

	// Free image
	freeRawImage(img);

	// Close parent to child read
	close(p2c[0]);
	// Close child to parent write
	close(c2p[1]);

	// Exit child process to stop loop
	printf("Worker %d is done\n", worker_id);
	exit(0);
}


static void* handle_thread(void* arg)
{
	// Cast argument type
	const compute_thread_task task = *(compute_thread_task*)arg;

	while (1)
	{
		// Get next row
		pthread_mutex_lock(&mutex);

		const int y = next_row++;

		pthread_mutex_unlock(&mutex);

		// Check if there are remaining rows
		if (y >= task.img_ptr->height)
			break;

		for (int x = 0; x < task.img_ptr -> width; x++)
		{
			// Determine the point in x,y space for that pixel
			const double xpos = task.xmin + x * (task.xmax - task.xmin) / task.img_ptr->width;
			const double ypos = task.ymin + y * (task.ymax - task.ymin) / task.img_ptr->height;

			// Compute the iterations at that point
			const int iters = iters_at_point(xpos, ypos, max_iter);

			// Set the pixel in the bitmap.
			setPixelCOLOR(task.img_ptr, x, y, iter_to_color(iters, max_iter));
		}
	}

	// Exit thread
	return NULL;
}


void compute_image( imgRawImage* img, const double xmin, const double xmax, const double ymin, const double ymax )
{
	pthread_t threads[num_threads];

	// Reset row tracker
	next_row = 0;

	// Create generic task
	compute_thread_task task = {
		.xmin		= xmin,
		.xmax		= xmax,
		.ymin		= ymin,
		.ymax		= ymax,
		.img_ptr	= img
	};

	// Create threads
	for (int i = 0; i < num_threads; i++)
	{
		pthread_create(&threads[i], NULL, handle_thread, &task);
	}

	// Wait for threads to finish
	for (int i = 0; i < num_threads; i++)
	{
		pthread_join(threads[i], NULL);
	}
}


int iters_at_point( double x, double y, int max )
{
	const double x0 = x;
	const double y0 = y;

	int iter = 0;

	while( (x*x + y*y <= 4) && iter < max ) {
		const double xt = x*x - y*y + x0;
		const double yt = 2*x*y + y0;

		x = xt;
		y = yt;

		iter++;
	}
	return iter;
}


int iter_to_color( const int i, const int max )
{
	const int color = 0xFFFFFF * i / (double) max;
	return color;
}


void show_help()
{
	printf("Use: mandel [options]\n");
	printf("Where options are:\n");
	printf("-m <max>    The maximum number of iterations per point. (default=1000)\n");
	printf("-x <coord>  X coordinate of image center point. (default=0)\n");
	printf("-y <coord>  Y coordinate of image center point. (default=0)\n");
	printf("-W <pixels> Width of the image in pixels. (default=1000)\n");
	printf("-H <pixels> Height of the image in pixels. (default=1000)\n");
	printf("-o <file>   Set output file. (default=mandel.jpg)\n");
	printf("-h          Show this help text.\n");
	printf("\nSome examples are:\n");
	printf("mandel -x -0.5 -y -0.5 -s 0.2\n");
	printf("mandel -x -.38 -y -.665 -s .05 -m 100\n");
	printf("mandel -x 0.286932 -y 0.014287 -s .0005 -m 1000\n\n");
}
