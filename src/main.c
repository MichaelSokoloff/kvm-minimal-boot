#include <stdio.h>
#include <stdlib.h>
#include <inttypes.h>
#include <stdint.h>
#include <linux/kvm.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <err.h>
#include <errno.h>

#ifndef BIOS_FILE
#define BIOS_FILE "/usr/share/seabios/bios-256k.bin"
#endif

#define BIOS_SIZE (256 * 1024)
#define RAM_SIZE  (2 * 1024 * 1024)
#define BIOS_DEBUG_PORT 0x402

int main(void)
{
    struct kvm_sregs sregs;
    struct kvm_regs regs;
    struct kvm_pit_config pit_config;
    int kvm_fd, vm_fd, vcpu_fd, kvm_run_size;
    uint8_t *mem, *bios_buf;
    FILE *f;
    struct kvm_run *kvm_run;

    /* 1. Открытие KVM */
    kvm_fd = open("/dev/kvm", O_RDWR | O_CLOEXEC);
    if (kvm_fd < 0) err(1, "open /dev/kvm");

    /* 2. Создание ВМ */
    vm_fd = ioctl(kvm_fd, KVM_CREATE_VM, 0);
    if (vm_fd < 0) err(1, "ioctl KVM_CREATE_VM");

    /* 3. Инициализация чипсета */
    if (ioctl(vm_fd, KVM_CREATE_IRQCHIP) < 0) err(1, "ioctl KVM_CREATE_IRQCHIP");

    memset(&pit_config, 0, sizeof(pit_config));
    if (ioctl(vm_fd, KVM_CREATE_PIT2, &pit_config) < 0) err(1, "ioctl KVM_CREATE_PIT2");

    /* 4. Создание vCPU */
    vcpu_fd = ioctl(vm_fd, KVM_CREATE_VCPU, 0);
    if (vcpu_fd < 0) err(1, "ioctl KVM_CREATE_VCPU");

    /* 5. Загрузка BIOS */
    f = fopen(BIOS_FILE, "rb");
    if (!f) err(1, "fopen %s", BIOS_FILE);

    bios_buf = malloc(BIOS_SIZE);
    if (!bios_buf) err(1, "malloc");
    if (fread(bios_buf, 1, BIOS_SIZE, f) != BIOS_SIZE) err(1, "fread bios");
    fclose(f);

    /* 6. Выделение гостевой памяти */
    mem = mmap(NULL, RAM_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) err(1, "mmap ram");

    struct kvm_userspace_memory_region region = {
        .slot           = 0,
        .flags          = 0,
        .guest_phys_addr= 0,
        .memory_size    = RAM_SIZE,
        .userspace_addr = (uintptr_t)mem
    };
    if (ioctl(vm_fd, KVM_SET_USER_MEMORY_REGION, &region) < 0)
        err(1, "ioctl KVM_SET_USER_MEMORY_REGION");

    /* SeaBIOS ожидает загрузку в верхнюю память (0xF0000..0xFFFFF) */
    memcpy(mem + 0x100000 - BIOS_SIZE, bios_buf, BIOS_SIZE);
    free(bios_buf);

    /* 7. Отображение kvm_run */
    kvm_run_size = ioctl(kvm_fd, KVM_GET_VCPU_MMAP_SIZE, 0);
    if (kvm_run_size < 0) err(1, "ioctl KVM_GET_VCPU_MMAP_SIZE");

    kvm_run = mmap(NULL, kvm_run_size, PROT_READ | PROT_WRITE, MAP_SHARED, vcpu_fd, 0);
    if (kvm_run == MAP_FAILED) err(1, "mmap kvm_run");

    /* 8. Инициализация CPU в Real Mode */
    ioctl(vcpu_fd, KVM_GET_SREGS, &sregs);

    sregs.cs.selector = 0xF000;
    sregs.cs.base     = 0xF0000;
    sregs.cs.limit    = 0xFFFF;
    sregs.cs.type     = 11; /* Code, exec, read, accessed */
    sregs.cs.present  = 1;
    sregs.cs.dpl      = 0;
    sregs.cs.db       = 0;
    sregs.cs.s        = 1;
    sregs.cs.g        = 0;

    struct kvm_segment data_seg = {
        .selector = 0, .base = 0, .limit = 0xFFFF,
        .type = 3, .present = 1, .s = 1
    };
    sregs.ds = sregs.es = sregs.fs = sregs.gs = sregs.ss = data_seg;

    sregs.cr0 = 0; /* Real mode */
    sregs.cr4 = 0;
    sregs.efer = 0;
    ioctl(vcpu_fd, KVM_SET_SREGS, &sregs);

    memset(&regs, 0, sizeof(regs));
    regs.rip    = 0xFFF0; /* Reset vector */
    regs.rflags = 0x2;    /* Reserved bit */
    ioctl(vcpu_fd, KVM_SET_REGS, &regs);

    /* 9. Главный цикл выполнения */
    while (1) {
        int ret = ioctl(vcpu_fd, KVM_RUN, 0);
        if (ret == -1) {
            if (errno == EINTR || errno == EAGAIN) continue;
            err(1, "KVM_RUN");
        }

        switch (kvm_run->exit_reason) {
            case KVM_EXIT_IO: {
                uint8_t *data = (uint8_t *)kvm_run + kvm_run->io.data_offset;
                for (uint32_t i = 0; i < kvm_run->io.count; i++) {
                    if (kvm_run->io.port == BIOS_DEBUG_PORT) {
                        if (kvm_run->io.direction == KVM_EXIT_IO_OUT) {
                            putchar(*data);
                            fflush(stdout);
                        } else {
                            *data = 0xE9; /* Подпись debug-порта */
                        }
                    }
                    data += kvm_run->io.size;
                }
                break;
            }
            case KVM_EXIT_HLT:
                printf("\n[VM] HLT instruction. Exiting.\n");
                goto cleanup;
            case KVM_EXIT_FAIL_ENTRY:
                errx(1, "VM-entry failed: reason 0x%"PRIx64,
                     (uint64_t)kvm_run->fail_entry.hardware_entry_failure_reason);
            case KVM_EXIT_INTERNAL_ERROR:
                errx(1, "KVM internal error. suberror: %u",
                     kvm_run->internal.suberror);
            case KVM_EXIT_MMIO:
                fprintf(stderr, "[VM] Unhandled MMIO at 0x%"PRIx64"\n",
                        (uint64_t)kvm_run->mmio.phys_addr);
                break;
            default:
                errx(1, "Unknown exit reason: %u", kvm_run->exit_reason);
        }
    }

cleanup:
    munmap(kvm_run, kvm_run_size);
    munmap(mem, RAM_SIZE);
    close(vcpu_fd);
    close(vm_fd);
    close(kvm_fd);
    return 0;
}
