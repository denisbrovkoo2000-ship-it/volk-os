/*
 * system.cpp - Системный слой ВолкОС
 * Версия: 0.1 (учебная)
 * Содержит инициализацию и основные сервисы ядра.
 * Объём: приблизительно 400 строк.
 */

// ------------------------------------------------------------
// 1. Глобальные макросы и определения типов
// ------------------------------------------------------------
typedef unsigned int   uint32_t;
typedef unsigned short uint16_t;
typedef unsigned char  uint8_t;
typedef uint32_t       size_t;

#define NULL        0
#define TRUE        1
#define FALSE       0

// ------------------------------------------------------------
// 2. Консольный вывод (VGA текстовый режим)
// ------------------------------------------------------------
volatile uint16_t* const VGA_MEMORY = (uint16_t*)0xB8000;
const int VGA_WIDTH  = 80;
const int VGA_HEIGHT = 25;
int cursor_x = 0, cursor_y = 0;
uint8_t vga_color = 0x0F;  // белый на чёрном

static inline uint16_t vga_entry(char c, uint8_t color) {
    return (uint16_t)c | (uint16_t)color << 8;
}

void console_putchar(char c) {
    if (c == '\n') {
        cursor_x = 0;
        cursor_y++;
    } else if (c == '\r') {
        cursor_x = 0;
    } else {
        VGA_MEMORY[cursor_y * VGA_WIDTH + cursor_x] = vga_entry(c, vga_color);
        cursor_x++;
    }
    if (cursor_x >= VGA_WIDTH) {
        cursor_x = 0;
        cursor_y++;
    }
    if (cursor_y >= VGA_HEIGHT) {
        // Простейший скролл: копируем строки вверх
        for (int y = 0; y < VGA_HEIGHT - 1; y++) {
            for (int x = 0; x < VGA_WIDTH; x++) {
                VGA_MEMORY[y * VGA_WIDTH + x] = VGA_MEMORY[(y + 1) * VGA_WIDTH + x];
            }
        }
        for (int x = 0; x < VGA_WIDTH; x++) {
            VGA_MEMORY[(VGA_HEIGHT - 1) * VGA_WIDTH + x] = vga_entry(' ', vga_color);
        }
        cursor_y = VGA_HEIGHT - 1;
    }
}

void console_write(const char* str, size_t len) {
    for (size_t i = 0; i < len; i++) {
        console_putchar(str[i]);
    }
}

void console_clear() {
    for (int y = 0; y < VGA_HEIGHT; y++) {
        for (int x = 0; x < VGA_WIDTH; x++) {
            VGA_MEMORY[y * VGA_WIDTH + x] = vga_entry(' ', vga_color);
        }
    }
    cursor_x = cursor_y = 0;
}

// ------------------------------------------------------------
// 3. Примитивный менеджер памяти (bump-аллокатор)
// ------------------------------------------------------------
static uint32_t heap_start = 0x200000; // 2 МиБ
static uint32_t heap_end   = 0x400000; // 4 МиБ
static uint32_t heap_ptr   = 0x200000;

void* kmalloc(size_t size) {
    if (heap_ptr + size > heap_end) return NULL;
    void* ptr = (void*)heap_ptr;
    heap_ptr += size;
    return ptr;
}

void kfree(void* ptr) {
    (void)ptr; // заглушка – освобождение не реализовано
}

// ------------------------------------------------------------
// 4. GDT (Глобальная таблица дескрипторов)
// ------------------------------------------------------------
struct gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
} __attribute__((packed));

struct gdt_ptr {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

gdt_entry gdt[3];
gdt_ptr   gdtp;

void gdt_set_gate(int num, uint32_t base, uint32_t limit, uint8_t access, uint8_t gran) {
    gdt[num].base_low    = base & 0xFFFF;
    gdt[num].base_mid    = (base >> 16) & 0xFF;
    gdt[num].base_high   = (base >> 24) & 0xFF;
    gdt[num].limit_low   = limit & 0xFFFF;
    gdt[num].granularity = (limit >> 16) & 0x0F;
    gdt[num].granularity |= gran & 0xF0;
    gdt[num].access      = access;
}

void gdt_init() {
    gdtp.limit = sizeof(gdt) - 1;
    gdtp.base  = (uint32_t)&gdt;
    gdt_set_gate(0, 0, 0, 0, 0);                    // нулевой дескриптор
    gdt_set_gate(1, 0, 0xFFFFFFFF, 0x9A, 0xCF);     // код ядра
    gdt_set_gate(2, 0, 0xFFFFFFFF, 0x92, 0xCF);     // данные ядра
    asm volatile("lgdt (%0)" : : "r"(&gdtp));
    asm volatile(
        "mov $0x10, %ax \n"
        "mov %ax, %ds   \n"
        "mov %ax, %es   \n"
        "mov %ax, %fs   \n"
        "mov %ax, %gs   \n"
        "mov %ax, %ss   \n"
        "ljmp $0x08, $1f\n"
        "1:             \n"
    );
}

// ------------------------------------------------------------
// 5. IDT (Таблица дескрипторов прерываний)
// ------------------------------------------------------------
struct idt_entry {
    uint16_t base_low;
    uint16_t sel;
    uint8_t  zero;
    uint8_t  flags;
    uint16_t base_high;
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

idt_entry idt[256];
idt_ptr   idtp;

void idt_set_gate(uint8_t num, uint32_t base, uint16_t sel, uint8_t flags) {
    idt[num].base_low  = base & 0xFFFF;
    idt[num].base_high = (base >> 16) & 0xFFFF;
    idt[num].sel       = sel;
    idt[num].zero      = 0;
    idt[num].flags     = flags;
}

void idt_init() {
    idtp.limit = sizeof(idt) - 1;
    idtp.base  = (uint32_t)&idt;
    // Заполняем нулями
    for (int i = 0; i < 256; i++)
        idt_set_gate(i, 0, 0, 0);
    asm volatile("lidt (%0)" : : "r"(&idtp));
}

// ------------------------------------------------------------
// 6. Ассемблерные заглушки прерываний
// ------------------------------------------------------------
// Эти глобальные метки будут установлены в IDT
asm(
".globl irq0\n"
"irq0:\n"
"    cli\n"
"    pushl $0\n"
"    pushl $32\n"
"    jmp irq_common\n"
".globl irq1\n"
"irq1:\n"
"    cli\n"
"    pushl $0\n"
"    pushl $33\n"
"    jmp irq_common\n"
".globl isr_syscall\n"
"isr_syscall:\n"
"    cli\n"
"    pushl $0\n"
"    pushl $0x80\n"
"    jmp irq_common\n"
);

asm(
"irq_common:\n"
"    pusha\n"
"    push %ds\n"
"    push %es\n"
"    push %fs\n"
"    push %gs\n"
"    mov $0x10, %ax\n"
"    mov %ax, %ds\n"
"    mov %ax, %es\n"
"    mov %ax, %fs\n"
"    mov %ax, %gs\n"
"    mov %esp, %eax\n"
"    push %eax\n"
"    call irq_handler\n"
"    pop %eax\n"
"    pop %gs\n"
"    pop %fs\n"
"    pop %es\n"
"    pop %ds\n"
"    popa\n"
"    add $8, %esp\n"
"    iret\n"
);

// Структура сохранённых регистров, соответствующая стеку после irq_common
struct regs32 {
    uint32_t gs, fs, es, ds;
    uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax;
    uint32_t int_no, err_code;
    uint32_t eip, cs, eflags, useresp, ss;
};

// Прототипы обработчиков
extern "C" void irq0();
extern "C" void irq1();
extern "C" void isr_syscall();
void irq_handler(regs32* r);

// ------------------------------------------------------------
// 7. Контроллер прерываний (PIC)
// ------------------------------------------------------------
#define PIC1        0x20
#define PIC2        0xA0
#define PIC1_CMD    PIC1
#define PIC1_DATA   (PIC1+1)
#define PIC2_CMD    PIC2
#define PIC2_DATA   (PIC2+1)
#define PIC_EOI     0x20

void pic_remap(int offset1, int offset2) {
    uint8_t a1, a2;
    a1 = inb(PIC1_DATA);
    a2 = inb(PIC2_DATA);
    outb(PIC1_CMD, 0x11);
    outb(PIC2_CMD, 0x11);
    outb(PIC1_DATA, offset1);
    outb(PIC2_DATA, offset2);
    outb(PIC1_DATA, 4);
    outb(PIC2_DATA, 2);
    outb(PIC1_DATA, 0x01);
    outb(PIC2_DATA, 0x01);
    outb(PIC1_DATA, a1);
    outb(PIC2_DATA, a2);
}

void pic_send_eoi(uint8_t irq) {
    if (irq >= 8)
        outb(PIC2_CMD, PIC_EOI);
    outb(PIC1_CMD, PIC_EOI);
}

// Заглушки inb/outb
static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}
static inline void outb(uint16_t port, uint8_t data) {
    asm volatile("outb %0, %1" : : "a"(data), "Nd"(port));
}

// ------------------------------------------------------------
// 8. Системный таймер (PIT)
// ------------------------------------------------------------
#define PIT_FREQ 1000  // частота тиков в Гц
uint32_t tick = 0;

void timer_init(uint32_t freq) {
    uint32_t divisor = 1193180 / freq;
    outb(0x43, 0x36);
    outb(0x40, divisor & 0xFF);
    outb(0x40, (divisor >> 8) & 0xFF);
}

void timer_handler() {
    tick++;
    schedule();  // вызов планировщика на каждом тике
}

// ------------------------------------------------------------
// 9. Драйвер клавиатуры (PS/2) с кольцевым буфером
// ------------------------------------------------------------
#define KB_BUFFER_SIZE 128
char kb_buffer[KB_BUFFER_SIZE];
int  kb_head = 0, kb_tail = 0;

// Таблица скан-кодов -> ASCII (очень упрощённая, без Shift)
char scancode_to_ascii(uint8_t scancode) {
    static char scanmap[] = {
        0, 0, '1','2','3','4','5','6','7','8','9','0','-','=', 0,
        0, 'q','w','e','r','t','y','u','i','o','p','[',']','\n', 0,
        'a','s','d','f','g','h','j','k','l',';','\'','`', 0,
        '\\','z','x','c','v','b','n','m',',','.','/', 0, '*', 0, ' ', 0
    };
    if (scancode < sizeof(scanmap)) return scanmap[scancode];
    return 0;
}

void keyboard_handler() {
    uint8_t scancode = inb(0x60);
    char ch = scancode_to_ascii(scancode);
    if (ch != 0) {
        int next = (kb_tail + 1) % KB_BUFFER_SIZE;
        if (next != kb_head) {
            kb_buffer[kb_tail] = ch;
            kb_tail = next;
        }
        // Эхо на консоль
        console_putchar(ch);
    }
}

int kb_read() {
    if (kb_head == kb_tail) return -1; // буфер пуст
    char c = kb_buffer[kb_head];
    kb_head = (kb_head + 1) % KB_BUFFER_SIZE;
    return c;
}

// ------------------------------------------------------------
// 10. Планировщик задач
// ------------------------------------------------------------
#define STACK_SIZE 4096
enum task_state { TASK_READY, TASK_RUNNING, TASK_TERMINATED };

struct task {
    int        pid;
    uint32_t   esp;          // значение ESP для этой задачи
    task_state state;
    task*      next;
};

task* current_task = NULL;
task* task_list    = NULL;
int   next_pid     = 1;

void task_exit();  // прототип

// Ассемблерное переключение контекста
void switch_context(task* next) {
    if (current_task == next) return;
    // Сохраняем ESP текущей задачи
    asm volatile("pusha; mov %%esp, %0" : "=m"(current_task->esp));
    current_task = next;
    // Загружаем ESP новой задачи и восстанавливаем регистры
    asm volatile("mov %0, %%esp; popa" : : "m"(current_task->esp));
}

void schedule() {
    if (!current_task || !current_task->next) return;
    task* next = current_task->next;
    while (next->state != TASK_READY && next != current_task)
        next = next->next;
    if (next->state == TASK_READY) {
        current_task->state = TASK_READY;
        next->state = TASK_RUNNING;
        switch_context(next);
    }
}

void task_create(void (*entry)()) {
    task* t = (task*)kmalloc(sizeof(task));
    t->pid   = next_pid++;
    t->state = TASK_READY;
    t->next  = NULL;

    uint8_t* stack = (uint8_t*)kmalloc(STACK_SIZE);
    // Указатель на вершину стека (растёт вниз)
    uint32_t* sp = (uint32_t*)(stack + STACK_SIZE);

    // Подготавливаем фрейм, который будет восстановлен через popa + ret
    // pusha сохраняет 8 регистров (edi, esi, ebp, esp, ebx, edx, ecx, eax)
    // затем после popa мы используем ret, поэтому адрес возврата должен быть ниже
    *(--sp) = (uint32_t)entry;  // адрес, на который перейдёт ret (функция задачи)
    // Заполняем фиктивные значения для popa (8 регистров)
    for (int i = 0; i < 8; i++) *(--sp) = 0;
    t->esp = (uint32_t)sp;

    // Вставляем в кольцевой список задач
    if (!task_list) {
        task_list = t;
        t->next = t;
    } else {
        t->next = task_list->next;
        task_list->next = t;
        task_list = t;
    }
    current_task = task_list;
}

void task_exit() {
    current_task->state = TASK_TERMINATED;
    schedule(); // передача управления другой задаче (не вернётся)
    while(1) {}
}

// ------------------------------------------------------------
// 11. Обработчик системных вызовов (int 0x80)
// ------------------------------------------------------------
#define SYS_WRITE   1
#define SYS_READ    2
#define SYS_EXIT    3
#define SYS_GETPID  4

void syscall_handler(regs32* r) {
    switch (r->eax) {
        case SYS_WRITE: {
            int fd = r->ebx;
            const char* buf = (const char*)r->ecx;
            int len = r->edx;
            if (fd == 1) { // stdout
                console_write(buf, len);
            }
            r->eax = len; // возвращаем число записанных байт
            break;
        }
        case SYS_READ: {
            int fd = r->ebx;
            char* buf = (char*)r->ecx;
            int len = r->edx;
            if (fd == 0) { // stdin
                int i = 0;
                while (i < len) {
                    int c = kb_read();
                    if (c == -1) {
                        schedule(); // буфер пуст – уступаем процессор
                        continue;
                    }
                    buf[i++] = (char)c;
                    if (c == '\n') break;
                }
                r->eax = i;
            } else r->eax = -1;
            break;
        }
        case SYS_EXIT:
            task_exit();
            break;
        case SYS_GETPID:
            r->eax = current_task ? current_task->pid : 0;
            break;
        default:
            r->eax = -1;
    }
}

// ------------------------------------------------------------
// 12. Центральный диспетчер прерываний
// ------------------------------------------------------------
void irq_handler(regs32* r) {
    if (r->int_no >= 32 && r->int_no <= 47) {
        if (r->int_no == 32) {
            timer_handler();
        } else if (r->int_no == 33) {
            keyboard_handler();
        }
        pic_send_eoi(r->int_no - 32);
    } else if (r->int_no == 0x80) {
        syscall_handler(r);
    }
}

// ------------------------------------------------------------
// 13. Инициализация всех подсистем (вызывается из kernel_main)
// ------------------------------------------------------------
void system_init() {
    console_clear();
    console_write("WolfOS kernel starting...\n", 25);

    gdt_init();
    idt_init();
    pic_remap(32, 40);

    // Регистрируем обработчики в IDT
    idt_set_gate(32, (uint32_t)irq0, 0x08, 0x8E);        // таймер
    idt_set_gate(33, (uint32_t)irq1, 0x08, 0x8E);        // клавиатура
    idt_set_gate(0x80, (uint32_t)isr_syscall, 0x08, 0x8E); // системный вызов

    timer_init(PIT_FREQ);
    // Здесь можно инициализировать клавиатуру (по умолчанию работает)

    // Создаём первую задачу – shell
    void kernel_shell();
    task_create(kernel_shell);

    console_write("System initialized. Starting tasks...\n", 37);
    asm volatile("sti"); // разрешаем прерывания и запускаем планировщик
    while(1) {
        // Основной цикл ожидания (таймер будет переключать задачи)
        asm volatile("hlt");
    }
}

// ------------------------------------------------------------
// 14. Простейшая оболочка (первая задача)
// ------------------------------------------------------------
void kernel_shell() {
    console_write("WolfOS shell. Type 'help'.\n", 29);
    char buf[128];
    while (1) {
        console_write("> ", 2);
        sys_read(0, buf, sizeof(buf)-1);  // будет вызывать int 0x80
        // эхо уже сделано в keyboard_handler, но добавим простую обработку
        buf[127] = 0;
        // ... здесь могла бы быть обработка команд
        sys_write(1, "\n", 1);
    }
}

// Заглушка sys_read/sys_write для использования внутри ядра (системные вызовы)
static inline int sys_write(int fd, const char* buf, int len) {
    int ret;
    asm volatile("int $0x80" : "=a"(ret) : "a"(SYS_WRITE), "b"(fd), "c"(buf), "d"(len));
    return ret;
}
static inline int sys_read(int fd, char* buf, int len) {
    int ret;
    asm volatile("int $0x80" : "=a"(ret) : "a"(SYS_READ), "b"(fd), "c"(buf), "d"(len));
    return ret;
}
