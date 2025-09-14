#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <liburing.h>

#define QUEUE_DEPTH 64
#define CHUNK_SIZE (1024 * 1024) // 1 MB chunks
#define MAX_IN_FLIGHT 16

void print_usage(const char *program_name) {
    fprintf(stderr, "Usage: %s <input_file> <output_file>\n", program_name);
    fprintf(stderr, "Stream data from input file to output file using io_uring\n");
}

int main(int argc, char *argv[]) {
    if (argc != 3) {
        print_usage(argv[0]);
        return EXIT_FAILURE;
    }

    const char *input_path = argv[1];
    const char *output_path = argv[2];

    int source_fd = open(input_path, O_RDONLY);
    if (source_fd < 0) {
        perror("Error opening input file");
        return EXIT_FAILURE;
    }

    int dest_fd = open(output_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (dest_fd < 0) {
        perror("Error opening output file");
        close(source_fd);
        return EXIT_FAILURE;
    }

    // Get file size
    struct stat st;
    if (fstat(source_fd, &st) < 0) {
        perror("Error getting file size");
        close(source_fd);
        close(dest_fd);
        return EXIT_FAILURE;
    }
    off_t file_size = st.st_size;

    // MMAP the source file
    void *source_data = mmap(NULL, file_size, PROT_READ, MAP_PRIVATE, source_fd, 0);
    if (source_data == MAP_FAILED) {
        perror("Error mmapping source file");
        close(source_fd);
        close(dest_fd);
        return EXIT_FAILURE;
    }

    // Setup io_uring
    struct io_uring ring;
    int ret = io_uring_queue_init(QUEUE_DEPTH, &ring, 0);
    if (ret < 0) {
        fprintf(stderr, "Error initializing io_uring: %s\n", strerror(-ret));
        munmap(source_data, file_size);
        close(source_fd);
        close(dest_fd);
        return EXIT_FAILURE;
    }

    printf("Copying %ld bytes from %s to %s...\n", file_size, input_path, output_path);

    off_t offset = 0;
    int submitted = 0;
    int operations_completed = 0;

    while (offset < file_size || submitted > 0) {
        // Check for completions without blocking
        struct io_uring_cqe *cqe;
        if (io_uring_peek_cqe(&ring, &cqe) == 0) {
            if (cqe->res < 0) {
                fprintf(stderr, "Write error: %s\n", strerror(-cqe->res));
                break;
            }
            io_uring_cqe_seen(&ring, cqe);
            submitted--;
            operations_completed++;

            // Progress indicator
            if (operations_completed % 10 == 0) {
                printf("\rProgress: %.1f%%", (double)offset / file_size * 100);
                fflush(stdout);
            }
        }

        // Submit new writes if we have data left and room in the queue
        while (submitted < MAX_IN_FLIGHT && offset < file_size) {
            size_t bytes_remaining = file_size - offset;
            size_t this_chunk_size = bytes_remaining < CHUNK_SIZE ? bytes_remaining : CHUNK_SIZE;

            struct io_uring_sqe *sqe = io_uring_get_sqe(&ring);
            if (!sqe) {
                break; // No more submission queue entries available
            }

            io_uring_prep_write(sqe, dest_fd, (char *)source_data + offset, this_chunk_size, offset);
            offset += this_chunk_size;
            submitted++;
        }

        // Submit the batch of requests to the kernel
        if (io_uring_submit(&ring) < 0) {
            perror("Error submitting io_uring requests");
            break;
        }

        // Wait if we've hit max in-flight and still have work to do
        if (submitted >= MAX_IN_FLIGHT && offset < file_size) {
            ret = io_uring_wait_cqe(&ring, &cqe);
            if (ret < 0) {
                fprintf(stderr, "Error waiting for completion: %s\n", strerror(-ret));
                break;
            }
            if (cqe->res < 0) {
                fprintf(stderr, "Write error: %s\n", strerror(-cqe->res));
                break;
            }
            io_uring_cqe_seen(&ring, cqe);
            submitted--;
            operations_completed++;
        }
    }

    printf("\rProgress: 100.0%%\n");
    printf("Copy completed. %d operations performed.\n", operations_completed);

    // Cleanup
    io_uring_queue_exit(&ring);
    munmap(source_data, file_size);
    close(source_fd);
    close(dest_fd);

    return EXIT_SUCCESS;
}