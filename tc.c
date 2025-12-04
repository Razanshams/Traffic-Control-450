#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <pthread.h>
#include <unistd.h>
#include <semaphore.h>
#include <sys/time.h>



#define NUM_CARS 8
int leftTurn = 5;
int rightTurn = 3;
int straight = 4;

sem_t semaphore;
sem_t front;
sem_t sem_N, sem_S, sem_E, sem_W; // semaphores for each direction
sem_t Q1, Q2, Q3, Q4; // semaphores for each quandrant of road


// Lane batching globals
pthread_mutex_t lane_mutex = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t  lane_cond  = PTHREAD_COND_INITIALIZER;


// number of cars currently queued for each lane
int lane_count[4] = {0, 0, 0, 0};

// Timing
struct timeval simStart;



double getSimTime() {
    struct timeval now;
    gettimeofday(&now, NULL);
    return (now.tv_sec - simStart.tv_sec) + (now.tv_usec - simStart.tv_usec)/1e6;
}
//


typedef enum { LEFT, STRAIGHT, RIGHT } TurnType;


typedef struct _directions {
char dir_original;
char dir_target;
} directions;


typedef struct _car {
int cid;
double arrival_time;
directions move;
int quadrants_released_early;
int first_in_lane;
} Car;

Car* lane_queue[4][10]; 
int lane_queue_count[4] = {0, 0, 0, 0};

typedef struct {
    sem_t* q[3];    // max 3 quadrants for left turn
    int count;     // how many are used
    int idx[3];
} QuadSet;


Car cars[NUM_CARS] = {
    {1, 1.1, {'^', '^'}, 0, 0},
    {2, 2.2, {'^', '^'}, 0, 0},
    {3, 3.3, {'^', '<'}, 0, 0},
    {4, 4.4, {'v', 'v'}, 0, 0},
    {5, 5.5, {'v', '>'}, 0, 0},
    {6, 6.6, {'^', '^'}, 0, 0},
    {7, 7.7, {'>', '^'}, 0, 0},
    {8, 8.8, {'<', '^'}, 0, 0}
};


sem_t* getSemaphore(char dir) {
    switch(dir) {
        case '^': return &sem_N;
        case 'v': return &sem_S;
        case '<': return &sem_W;
        case '>': return &sem_E;
    }
    return NULL; // should not happen
}

int dirIndex(char d) {
    switch (d) {
        case '^': return 0; // North
        case '>': return 1; // East
        case 'v': return 2; // South
        case '<': return 3; // West
    }
    return -1;
}


TurnType getTurnType(Car* c) {
    char from = c->move.dir_original;
    char to = c->move.dir_target;

    if ((from == '^' && to == '<') || (from == '>' && to == '^') ||
        (from == 'v' && to == '>') || (from == '<' && to == 'v')) {
        return LEFT;
    } else if ((from == '^' && to == '^') || (from == 'v' && to == 'v') ||
               (from == '<' && to == '<') || (from == '>' && to == '>')) {
        return STRAIGHT;
    } else {
        return RIGHT; 
    }
}

QuadSet getQuadrants(Car* c) {
    QuadSet s = {.count = 0};
    TurnType t = getTurnType(c);

    if (t == STRAIGHT) {
        s.count = 2;
        if (c->move.dir_original == '^') {
            s.q[0] = &Q4; s.idx[0] = 4;
            s.q[1] = &Q2; s.idx[1] = 2;
        } else if (c->move.dir_original == 'v') {
            s.q[0] = &Q1; s.idx[0] = 1;
            s.q[1] = &Q3; s.idx[1] = 3;
        } else if (c->move.dir_original == '<') {
            s.q[0] = &Q2; s.idx[0] = 2;
            s.q[1] = &Q1; s.idx[1] = 1;
        } else if (c->move.dir_original == '>') {
            s.q[0] = &Q3; s.idx[0] = 3;
            s.q[1] = &Q4; s.idx[1] = 4;
        }
    }
    else if (t == RIGHT) {
        s.count = 1;
        if (c->move.dir_original == '^') {
            s.q[0] = &Q4; s.idx[0] = 4;
        } else if (c->move.dir_original == 'v') {
            s.q[0] = &Q1; s.idx[0] = 1;
        } else if (c->move.dir_original == '<') {
            s.q[0] = &Q2; s.idx[0] = 2;
        } else if (c->move.dir_original == '>') {
            s.q[0] = &Q3; s.idx[0] = 3;
        }
    }
    else if (t == LEFT) {
        s.count = 3;
        if (c->move.dir_original == '^') {
            s.q[0] = &Q4; s.idx[0] = 4;
            s.q[1] = &Q2; s.idx[1] = 2;
            s.q[2] = &Q1; s.idx[2] = 1;
        } else if (c->move.dir_original == 'v') {
            s.q[0] = &Q1; s.idx[0] = 1;
            s.q[1] = &Q3; s.idx[1] = 3;
            s.q[2] = &Q4; s.idx[2] = 4;
        } else if (c->move.dir_original == '<') {
            s.q[0] = &Q2; s.idx[0] = 2;
            s.q[1] = &Q1; s.idx[1] = 1;
            s.q[2] = &Q3; s.idx[2] = 3;
        } else if (c->move.dir_original == '>') {
            s.q[0] = &Q3; s.idx[0] = 3;
            s.q[1] = &Q4; s.idx[1] = 4;
            s.q[2] = &Q2; s.idx[2] = 2;
        }
    }

    return s;
}

void sortQuadrants(QuadSet* qs) {
    for (int i = 0; i < qs->count - 1; i++) {
        for (int j = i + 1; j < qs->count; j++) {
            if (qs->idx[j] < qs->idx[i]) {
                sem_t* tmp = qs->q[i];
                qs->q[i] = qs->q[j];
                qs->q[j] = tmp;

                int tmp2 = qs->idx[i];
                qs->idx[i] = qs->idx[j];
                qs->idx[j] = tmp2;
            }
        }
    }
}



void ArriveIntersection(Car* c) {
    sem_t* front = getSemaphore(c->move.dir_original);
    int d = dirIndex(c->move.dir_original);

    pthread_mutex_lock(&lane_mutex);

    // join lane queue
    lane_queue[d][lane_queue_count[d]++] = c;
    lane_count[d]++;

    
    if (lane_count[d] == 1) {
        c->first_in_lane = 1;
        //printf("Car %d is first in lane %d\n", c->cid, d);
        // allow the head-of-line for this lane to proceed
    }

    pthread_mutex_unlock(&lane_mutex);

   
     //clock_gettime(CLOCK_REALTIME, &ts);
     //printf("[REAL %ld.%03ld] Starting sleep\n", ts.tv_sec, ts.tv_nsec / 1000000);
     usleep(2000000);
     //clock_gettime(CLOCK_REALTIME, &ts);
     //printf("[REAL %ld.%03ld] Finished sleep\n", ts.tv_sec, ts.tv_nsec / 1000000);
    

    sem_wait(front);
}
    
   
void CrossIntersection(Car* c) {
    QuadSet qs = getQuadrants(c);
    sortQuadrants(&qs);
    TurnType turn = getTurnType(c);
    sem_t* front = getSemaphore(c->move.dir_original);
    int d = dirIndex(c->move.dir_original);

     
    // Acquire required quadrants in global order (prevents deadlock)
    for (int i = 0; i < qs.count; i++) {
        sem_wait(qs.q[i]);
        sem_wait(&semaphore);
        //printf("Car %d locked quadrant %d\n", c->cid, qs.idx[i]);
        sem_post(&semaphore);
    }

     sem_post(front);

    // Realease quadrants right away when the car is first in lane and there are cars behind
    if (c->first_in_lane == 1 && lane_count[d] > 1) {
       
        
        c->quadrants_released_early = 1;

        for (int i = 0; i < qs.count; i++) {
        sem_post(qs.q[i]);
        sem_wait(&semaphore);
        //printf("(early realease) Car %d unlocked quadrant %d\n", c->cid, qs.idx[i]);
        sem_post(&semaphore);
    }
        pthread_mutex_lock(&lane_mutex);
        for (int i = 0; i < lane_queue_count[d]; i++) {
            if (lane_queue[d][i] == c && i + 1 < lane_queue_count[d]) {
                lane_queue[d][i + 1]->first_in_lane = 1;
                //printf("Car %d is now first in lane %d\n", lane_queue[d][i + 1]->cid, d);

                sem_post(getSemaphore(lane_queue[d][i + 1]->move.dir_original));
                break;
            }
        }
    pthread_mutex_unlock(&lane_mutex);
    }
    
    int sleepTime = 0;
    switch(turn) {
        case LEFT: sleepTime = leftTurn; break;
        case STRAIGHT: sleepTime = straight; break;
        case RIGHT: sleepTime = rightTurn; break;
    }

    sem_wait(&semaphore);
    printf("Time %.1f: Car %d (%c %c)       crossing\n", getSimTime(), c->cid, c->move.dir_original, c->move.dir_target);
    sem_post(&semaphore);

    pthread_mutex_lock(&lane_mutex);
    lane_count[d]--;
    pthread_mutex_unlock(&lane_mutex);

    //printf("Time %.1f: before Car %d (%c %c) crosses\n", getSimTime(), c->cid, c->move.dir_original, c->move.dir_target);
    usleep(sleepTime * 1000000); // simulate crossing
    //printf("Time %.1f: after Car %d (%c %c) crosses\n", getSimTime(), c->cid, c->move.dir_original, c->move.dir_target);
}




void ExitIntersection(Car* c) {
    QuadSet qs = getQuadrants(c);
    sortQuadrants(&qs);

    if(!c->quadrants_released_early) {
    for (int i = 0; i < qs.count; i++) {
        sem_post(qs.q[i]);
        sem_wait(&semaphore);
        //printf("(Regular Release) Car %d unlocked quadrant %d\n", c->cid, qs.idx[i]);
        sem_post(&semaphore);
    }
}

    sem_wait(&semaphore);
    printf("Time %.1f: Car %d (%c %c)               exiting\n", getSimTime(), c->cid,
           c->move.dir_original, c->move.dir_target);
    sem_post(&semaphore);
}




void CarMovement(Car* c) {


ArriveIntersection(c);
CrossIntersection(c);
ExitIntersection(c);
}


void* threadfunc(void *arg) {
        Car* c = (Car*)arg;
        usleep((useconds_t)(c->arrival_time * 1e6)); // sleep until arrival time
       
        sem_wait(&semaphore);
        printf("Time %.1f: Car %d (%c %c) arriving\n", c->arrival_time, c->cid, c->move.dir_original, c->move.dir_target);
        sem_post(&semaphore);
        CarMovement(c);
}


int main(void) {
   
    // initialize semaphore, only to be used with threads in this process, set value to 1
    sem_init(&semaphore, 0, 1);


    sem_init(&sem_N, 0, 1);
    sem_init(&sem_S, 0, 1);
    sem_init(&sem_E, 0, 1);
    sem_init(&sem_W, 0, 1);


    sem_init(&Q1, 0, 1);
    sem_init(&Q2, 0, 1);
    sem_init(&Q3, 0, 1);
    sem_init(&Q4, 0, 1);


    gettimeofday(&simStart, NULL); // record start of simulation


   
    pthread_t *mythread = malloc(sizeof(pthread_t) * NUM_CARS);


    // start the thread
    printf("Starting threads, code by Razan Shams\n");
   
    for (int i = 0; i < NUM_CARS; i++) {
        pthread_create(&mythread[i], NULL, (void*)threadfunc, &cars[i]);
    }


    getchar();
   
    sem_wait(&semaphore);
    printf("Semaphore locked.\n");
   
    // do stuff with whatever is shared between threads
    getchar();
   
    printf("Semaphore unlocked.\n");
    sem_post(&semaphore);
   
    getchar();
   
    return 0;
} 









