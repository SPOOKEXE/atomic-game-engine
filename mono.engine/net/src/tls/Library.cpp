#include "Library.hpp"

#include <condition_variable>
#include <mbedtls/ssl_ciphersuites.h>
#include <mbedtls/threading.h>
#include <mutex>
#include <new>
#include <psa/crypto.h>

namespace engine::net::tls {
	namespace {
		// What mbedTLS asks of a lock, over the standard library. A failure is a
		// number, because these are called from C.
		int MakeMutex(mbedtls_platform_mutex_t *mutex) {
			mutex->Held = new (std::nothrow) std::mutex;
			return mutex->Held == nullptr ? PSA_ERROR_INSUFFICIENT_MEMORY : 0;
		}

		void FreeMutex(mbedtls_platform_mutex_t *mutex) {
			delete static_cast<std::mutex *>(mutex->Held);
			mutex->Held = nullptr;
		}

		int Lock(mbedtls_platform_mutex_t *mutex) {
			static_cast<std::mutex *>(mutex->Held)->lock();
			return 0;
		}

		int Unlock(mbedtls_platform_mutex_t *mutex) {
			static_cast<std::mutex *>(mutex->Held)->unlock();
			return 0;
		}

		using Condition = std::condition_variable_any;

		int MakeCondition(mbedtls_platform_condition_variable_t *condition) {
			condition->Held = new (std::nothrow) Condition;
			return condition->Held == nullptr ? PSA_ERROR_INSUFFICIENT_MEMORY : 0;
		}

		void FreeCondition(mbedtls_platform_condition_variable_t *condition) {
			delete static_cast<Condition *>(condition->Held);
			condition->Held = nullptr;
		}

		int WakeOne(mbedtls_platform_condition_variable_t *condition) {
			static_cast<Condition *>(condition->Held)->notify_one();
			return 0;
		}

		int WakeAll(mbedtls_platform_condition_variable_t *condition) {
			static_cast<Condition *>(condition->Held)->notify_all();
			return 0;
		}

		int Wait(mbedtls_platform_condition_variable_t *condition, mbedtls_platform_mutex_t *mutex) {
			static_cast<Condition *>(condition->Held)->wait(*static_cast<std::mutex *>(mutex->Held));
			return 0;
		}
	}

	const std::string &LibraryFailure() {
		static const std::string FAILURE = [] {
			mbedtls_threading_set_alt(
				MakeMutex, FreeMutex, Lock, Unlock, MakeCondition, FreeCondition, WakeOne, WakeAll, Wait
			);
			// The first call fills a table without a lock.
			mbedtls_ssl_list_ciphersuites();
			const psa_status_t status = psa_crypto_init();
			return status == PSA_SUCCESS ? std::string()
										 : "the TLS library could not start (" + std::to_string(status) + ")";
		}();
		return FAILURE;
	}
}
