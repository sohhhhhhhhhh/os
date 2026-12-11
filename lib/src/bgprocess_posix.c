#include "bgprocess_internal.h"

#include <stdlib.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

struct bg_process {
    pid_t pid;
    int   finished;
    int   exit_code;
};

int bg_start(const char *const argv[], bg_process **out) //Запускает дочерний процесс. Через &p отдаёт указатель на данные процесса. Через return сообщает результат работы библиотеки.
{
    if (!argv || !argv[0] || !out) return BG_ERR_ARGS;
    *out = NULL;

    bg_process *p = calloc(1, sizeof(*p));
    if (!p) return BG_ERR_NOMEM;

    pid_t pid = fork();
    if (pid < 0) {
        bg_set_os_error(errno);
        free(p);
        return BG_ERR_START;
    }

    if (pid == 0) {
        // ребёнок
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }

    // родитель: запомнили номер ребёнка и сразу вернулись
    p->pid = pid;
    *out = p;
    return BG_OK;
}

static int wait_impl(bg_process *p, int *exit_code, int options)
{
    if (!p) return BG_ERR_ARGS;

    if (!p->finished) {
        int status;
        pid_t r = waitpid(p->pid, &status, options);//Возвращаемое значение waitpid это PID при получении статуса, 0 при отсутствии готового результата в неблокирующем режиме или -1 при ошибке.
        if (r == 0) return BG_RUNNING; //Сам status ОС записывает по адресу &status. Это закодированное состояние. WIFEXITED(status) проверяет обычное завершение, WEXITSTATUS(status) извлекает код. Для завершения сигналом номер даёт WTERMSIG, а библиотека кодирует его по соглашению 128 + номер сигнала.
        if (r < 0) {//- finished запоминает, что результат уже получен. Когда waitpid забрал завершившегося ребёнка, повторно получить этот статус у ОС уже нельзя. Поэтому последующий bg_wait может вернуть сохранённый exit_code, если первым его получил bg_try_wait.
            bg_set_os_error(errno);
            return BG_ERR_WAIT;
        }

        if (WIFEXITED(status))
            p->exit_code = WEXITSTATUS(status);   // сам завершился
        else
            p->exit_code = 128 + WTERMSIG(status); // убили сигналом
        p->finished = 1;
    }
    if (exit_code) *exit_code = p->exit_code;
    return BG_OK;
}

int bg_wait(bg_process *p, int *exit_code)     { return wait_impl(p, exit_code, 0); } //Ждёт завершения. При успехе записывает код ребёнка в code
int bg_try_wait(bg_process *p, int *exit_code) { return wait_impl(p, exit_code, WNOHANG); }//	Проверяет без блокировки. Возвращает BG_RUNNING, если завершения ещё нет.
long bg_pid(const bg_process *p)               { return p ? (long)p->pid : -1; }//	Возвращает PID, а для NULL возвращает -1.
void bg_free(bg_process *p)                    { free(p); }//Освобождает выделенную память. На Windows также закрывает HANDLE. Процесс продолжит работу, если ещё жив.