#include <windows.h>
#include <iostream>
#include <string>
#include <vector>
#include <strsafe.h>

#define WORKER_COUNT 10
#define SEMAPHORE_LIMIT 3
#define NAMED_MUTEX_NAME L"Global\\MyLab1_SingleInstanceMutex"
#define SEMAPHORE_NAME L"Global\\MyLab1_Semaphore"
#define START_EVENT_NAME L"Global\\MyLab1_StartEvent"

using namespace std;

CRITICAL_SECTION csConsole;

// Функція для безпечного виводу в консоль (використовує Critical Section)
void SafePrint(const string& msg) {
    EnterCriticalSection(&csConsole);
    cout << msg << endl;
    LeaveCriticalSection(&csConsole);
}

// Логіка процесу-нащадка (CHILD)
void RunChildMode(char* handleStr) {
    HANDLE hInheritedMutex = (HANDLE)(uintptr_t)strtoull(handleStr, NULL, 10);

    SafePrint("[Child] Process started. Inherited Mutex Handle: " + string(handleStr));

    // Очікування захоплення успадкованого м'ютекса
    DWORD dwWaitResult = WaitForSingleObject(hInheritedMutex, INFINITE);
    if (dwWaitResult == WAIT_OBJECT_0) {
        SafePrint("[Child] Mutex acquired. Doing some work...");
        Sleep(1000); // Імітація роботи
        ReleaseMutex(hInheritedMutex);
        SafePrint("[Child] Mutex released. Exiting.");
    }
    else {
        SafePrint("[Child] Failed to acquire mutex. Error: " + to_string(GetLastError()));
    }
}

// Логіка процесу-робітника (WORKER)
void RunWorkerMode(int id) {
    // Відкриваємо іменований семафор
    HANDLE hSemaphore = OpenSemaphore(SEMAPHORE_ALL_ACCESS, FALSE, SEMAPHORE_NAME);
    // Відкриваємо подію для старту (щоб почати одночасно)
    HANDLE hStartEvent = OpenEvent(EVENT_ALL_ACCESS, FALSE, START_EVENT_NAME);

    if (hSemaphore == NULL || hStartEvent == NULL) {
        SafePrint("[Worker " + to_string(id) + "] Error opening sync objects.");
        return;
    }

    // Чекаємо команди "Старт" від головного процесу (Подія)
    WaitForSingleObject(hStartEvent, INFINITE);

    SafePrint("[Worker " + to_string(id) + "] Ready to enter semaphore...");

    // Чекаємо дозволу семафора (макс 3 потоки)
    DWORD dwWaitResult = WaitForSingleObject(hSemaphore, INFINITE);

    if (dwWaitResult == WAIT_OBJECT_0) {
		// Критична секція роботи (макс 3 потоки одночасно)
        string msg = " -> [Worker " + to_string(id) + "] WORKING! (Inside Semaphore)";
        SafePrint(msg);

        // Імітація тривалої роботи
        Sleep(3000);

        SafePrint(" <- [Worker " + to_string(id) + "] Finished.");

        // Звільняємо слот семафора
        if (!ReleaseSemaphore(hSemaphore, 1, NULL)) {
            SafePrint("Error releasing semaphore");
        }
    }

    Sleep(4000);

    CloseHandle(hSemaphore);
    CloseHandle(hStartEvent);
}

// Головний процес
int main(int argc, char* argv[]) {
    InitializeCriticalSection(&csConsole);

	// 1. Перевірка аргументів командного рядка для визначення режиму роботи
    if (argc > 1) {
        if (string(argv[1]) == "--child" && argc == 3) {
            RunChildMode(argv[2]);
            return 0;
        }
        if (string(argv[1]) == "--worker" && argc == 3) {
            RunWorkerMode(atoi(argv[2]));
            return 0;
        }
    }

    // 2. SINGLE INSTANCE CHECK (Іменований м'ютекс)
    HANDLE hSingleInstanceMutex = CreateMutex(NULL, TRUE, NAMED_MUTEX_NAME);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        cerr << "[Main] Another instance is already running! Exiting." << endl;
        return 1;
    }
    cout << "[Main] Main process started." << endl;

	// 3. Створення синхронізаційних об'єктів:

    // Анонімний м'ютекс для успадкування
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE; // Дозволяємо успадкування

    HANDLE hAnonymousMutex = CreateMutex(&sa, FALSE, NULL);

    // Іменований Семафор (Макс 3)
    HANDLE hSemaphore = CreateSemaphore(NULL, SEMAPHORE_LIMIT, SEMAPHORE_LIMIT, SEMAPHORE_NAME);

    // Подія (Event) для старту робітників
    HANDLE hStartEvent = CreateEvent(NULL, TRUE, FALSE, START_EVENT_NAME); // Manual Reset

    // Таймер
    HANDLE hTimer = CreateWaitableTimer(NULL, TRUE, NULL);

    // 4.Запуск процесу-нащадка (з передачею Handle)
    STARTUPINFOA si;
    PROCESS_INFORMATION piChild;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&piChild, sizeof(piChild));

    // Формуємо команду: "prog.exe --child <handle_int>"
    string childCmd = string(argv[0]) + " --child " + to_string((uintptr_t)hAnonymousMutex);

    if (CreateProcessA(NULL, &childCmd[0], NULL, NULL, TRUE, 0, NULL, NULL, &si, &piChild)) {
        cout << "[Main] Created Child process. Handle passed: " << (uintptr_t)hAnonymousMutex << endl;
    }
    else {
        cerr << "[Main] Failed to create child." << endl;
    }

	// 5. Запуск 10 робітників (WORKER)
    vector<HANDLE> workerHandles;
    for (int i = 0; i < WORKER_COUNT; ++i) {
        STARTUPINFOA siWorker;
        PROCESS_INFORMATION piWorker;
        ZeroMemory(&siWorker, sizeof(siWorker));
        siWorker.cb = sizeof(siWorker);

        string workerCmd = string(argv[0]) + " --worker " + to_string(i + 1);

        if (CreateProcessA(NULL, &workerCmd[0], NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, NULL, &siWorker, &piWorker)) {
            workerHandles.push_back(piWorker.hProcess);
            CloseHandle(piWorker.hThread); // Закриваємо дескриптор потоку
        }
    }
    cout << "[Main] 10 Workers created. Signaling Start Event..." << endl;

    // Даємо сигнал робітникам почати (Подія)
    SetEvent(hStartEvent);

    // 6.Робота з таймером (Waitable Timer)
    cout << "[Main] Timer started for 5 seconds..." << endl;
    LARGE_INTEGER liDueTime;
    liDueTime.QuadPart = -50000000LL; // 5 секунд
    SetWaitableTimer(hTimer, &liDueTime, 0, NULL, NULL, 0);

    // Чекаємо спрацьовування таймера
    WaitForSingleObject(hTimer, INFINITE);
    cout << "\n[Main] --- TIMER EXPIRED (5 seconds passed) ---\n" << endl;

    // 7. Перевірка стану процесів

    cout << "\n[Main] Waiting for workers to finish..." << endl;

    for (int i = 0; i < workerHandles.size(); ++i) {
        WaitForSingleObject(workerHandles[i], INFINITE);
        cout << " -> Worker " << (i + 1) << " has FINISHED!" << endl;
    }

    cout << "[Main] All worker processes have successfully finished." << endl;

	// 8. Прибирання ресурсів
    CloseHandle(hSingleInstanceMutex);
    CloseHandle(hAnonymousMutex);
    CloseHandle(hSemaphore);
    CloseHandle(hStartEvent);
    CloseHandle(hTimer);
    CloseHandle(piChild.hProcess);
    CloseHandle(piChild.hThread);
    for (auto h : workerHandles) CloseHandle(h);
    DeleteCriticalSection(&csConsole);

    cout << "[Main] Exiting." << endl;
    return 0;
}