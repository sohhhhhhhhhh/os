#include "plat.h"
#include "bgprocess.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOG_PATH "log.txt"

static int *g_counter;  // в общей памяти
static atomic_int  g_stop;  // 1 = потокам пора заканчивать
static const char *g_self; // argv[0], чтобы запускать свои копии (запоминает имя, с которым запустили программ)

//вызывать только под plat_lock, тогда строки не перемешиваются
static void log_msg(const char *msg)//	Получает время и PID, открывает log.txt через fopen(..., "a"), пишет строку через fprintf, закрывает через fclose. "a" означает добавление в конец. При ошибке открытия текущий код пропускает запись.
{
    char t[32];
    plat_now(t, sizeof(t));
    FILE *f = fopen(LOG_PATH, "a");
    if (!f) return;
    fprintf(f, "[%s] PID=%ld %s\n", t, plat_pid(), msg);
    fclose(f);
}

static void log_counter(const char *text)
{//через snprintf формирует строку со значением *g_counter в буфере ограниченного размера и передаёт её в log_msg.
    char msg[64];
    snprintf(msg, sizeof(msg), "%s%sCounter: %d", text, text[0] ? " " : "", *g_counter);
    log_msg(msg);
}

//копии

static int run_copy1(void)
{
    plat_lock();
    log_msg("[COPY1] start");
    *g_counter += 10;
    log_counter("[COPY1] +10.");
    log_msg("[COPY1] exit");
    plat_unlock();
    return 0; //захватывает общий замок, записывает старт, делает *g_counter += 10, пишет результат и выход, освобождает замок.
}

static int run_copy2(void)
{
    plat_lock();
    log_msg("[COPY2] start");
    *g_counter *= 2;
    log_counter("[COPY2] *2.");
    plat_unlock();//захватывает замок и умножает значение. Отпускает замок до ожидания двух секунд. После паузы снова захватывает его, делит текущее значение, пишет результат и выход

    plat_sleep_ms(2000);

    plat_lock();
    *g_counter /= 2;
    log_counter("[COPY2] /2.");
    log_msg("[COPY2] exit");
    plat_unlock();
    return 0;
}

//запускает копию, если прошлая уже закончилась
static void spawn_copy(bg_process **slot, const char *arg, const char *name)//bg_process **slot в spawn_copy нужен по той же причине, что bg_process **out в первой лабе. Функции передают &copy1, чтобы она могла заменить сам указатель copy1. Если бы ей передали только copy1, она получила бы копию значения указателя.
{
    char msg[64]; //slot -- адрес переменной copy1

    if (*slot) {
        if (bg_try_wait(*slot, NULL) == BG_RUNNING) {
            snprintf(msg, sizeof(msg), "%s still running, skip", name);
            plat_lock();
            log_msg(msg);//
            plat_unlock();
            return;
        }
        bg_free(*slot);
        *slot = NULL;//Записать NULL прямо в переменную copy1 логгер
    }

    const char *argv[] = { g_self, arg, NULL };
    if (bg_start(argv, slot) != BG_OK) {
        snprintf(msg, sizeof(msg), "%s start failed", name);
        plat_lock();
        log_msg(msg);
        plat_unlock();
    } //получает адрес переменной copy1 или copy2. Если предыдущая копия ещё работает, пишет still running, skip. Если она завершилась, освобождает её структуру. Затем запускает g_self с нужным аргументом через bg_start.
}

// потоки

// у всех: раз в 300 мс +1
static void timer_thread(void) //меняет счётчик
{
    while (!atomic_load(&g_stop)) {//Пара atomic_store и atomic_load позволяет безопасно передать команду  выйти без отдельного замка.
        plat_sleep_ms(300);
        plat_lock();
        (*g_counter)++;
        plat_unlock();
    }
}

// раз в 1 с лог, раз в 3 с копии, но только у главного
// если главный закрылся, его место займёт кто-то из остальных
static void logger_thread(void) //	Пытается стать ведущим. Раз в секунду просыпается. Ведомый повторяет попытку, ведущий пишет значение. Каждую третью итерацию ведущего вызывается spawn_copy отдельно для каждого типа. При выходе ждёт оставшиеся копии через bg_wait и освобождает их.
{
    bg_process *copy1 = NULL, *copy2 = NULL;
    int master = plat_try_master();
    int sec = 0;
    if (master) printf("я главный\n");

    while (!atomic_load(&g_stop)) {
        plat_sleep_ms(1000);

        if (!master) {
            master = plat_try_master();
            if (!master) continue;
            printf("теперь я главный\n");
        }

        plat_lock();
        log_counter("");
        plat_unlock();

        if (++sec % 3 == 0) {
            spawn_copy(&copy1, "--copy1", "COPY1");
            spawn_copy(&copy2, "--copy2", "COPY2");
        }
    }//У логгера два указателя, по одному на каждую копию. Каждые три итерации он проверяет их без ожидания. При выходе он дожидается оставшихся детей и освобождает структуры. На POSIX ожидание позволяет забрать статус ребёнка, чтобы не оставлять зомби

    // дождаться копий, чтобы не оставлять зомби
    if (copy1) { bg_wait(copy1, NULL); bg_free(copy1); }
    if (copy2) { bg_wait(copy2, NULL); bg_free(copy2); }
}

//main

int main(int argc, char **argv)
{  //Определяет режим через argc и strcmp, вызывает plat_init, берёт указатель через plat_counter, запускает потоки для обычного режима. Затем читает команды и ждёт завершения потоков при выходе.
    g_self = argv[0];

    if (argc > 1 && strcmp(argv[1], "--reset") == 0) {
        plat_reset();
        printf("общая память и замок удалены\n");
        return 0;
    }

    if (plat_init() != 0) {
        printf("не получилось открыть общую память\n");
        return 1;
    }
    g_counter = plat_counter();

    if (argc > 1 && strcmp(argv[1], "--copy1") == 0) return run_copy1();//argc > 1 проверяет, что первый аргумент есть.  если аргумента нет, сравнение пропускается. strcmp возвращает 0, когда две строки одинаковые
    if (argc > 1 && strcmp(argv[1], "--copy2") == 0) return run_copy2();

    plat_lock();
    log_msg("Process started");
    plat_unlock();
    printf("PID %ld\n", plat_pid());

    plat_thread *timer  = plat_thread_start(timer_thread);
    plat_thread *logger = plat_thread_start(logger_thread);
    if (!timer || !logger) {
        printf("не получилось запустить потоки\n");
        return 1;
    }

    printf("введи число чтобы поменять счётчик, q чтобы выйти\n");
    char line[64]; //(разрешит 123abc как 123.)
    while (fgets(line, sizeof(line), stdin)) {//ждёт строку. Главный поток может стоять на этой строке сколько угодно, а два фоновых потока продолжат работать.
        if (line[0] == 'q') break;
        if (line[0] == '\n') continue;

        char *end;
        long v = strtol(line, &end, 10); //преобразует начало строки в long в десятичной системе. Через end возвращает адрес первого символа, который не вошёл в число. end == line означает, что ни одной цифры не разобрано. Затем main под блокировкой записывает (int)v в общую память.
        if (end == line) {
            printf("это не число\n");
            continue;
        }

        plat_lock();
        *g_counter = (int)v;
        log_counter("Changed by user.");
        plat_unlock();
        printf("ок\n");
    }

    atomic_store(&g_stop, 1); //2 фоновых потока читают этот флаг через atomic_load. Атомарный тип нужен, потому что один поток пишет переменную, а другие читают.
    plat_thread_join(timer);//ждёт, пока поток действительно закончит работу.
    plat_thread_join(logger);
    //g_stop останавливает потоки текущего процесса
    plat_lock();
    log_msg("Process exit");
    plat_unlock();
    return 0;
}
