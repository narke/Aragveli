/*
 * Copyright (c) 2017, 2026 Konstantin Tcholokachvili
 * All rights reserved.
 * Use of this source code is governed by a MIT license that can be
 * found in the LICENSE file.
 */

#include <arch/x86/spinlock.h>
#include <drivers/vbe.h>
#include <lib/types.h>
#include "stdio.h"
#include "string.h"
#include "stdarg.h"
#include "stdbool.h"

static spinlock_t console_lock = SPINLOCK_INIT;

static void
print_hex(unsigned long int number, int width)
{
	char buffer[16]; /* Flawfinder: ignore */
	int i = 0;

	do
	{
		int n = number % 16;
		buffer[i++] = (char)(n < 10 ? n + '0' : n + 87);
		number /= 16;
	} while (number != 0);

	for (; width > i; width--)
	{
		vbe_draw_character('0');
	}

	for (i = i - 1; i >= 0; i--)
	{
		vbe_draw_character(buffer[i]);
	}
}

static void
__vprintf(const char *fmt, va_list args)
{
	bool format_modifiers = false;
	bool prefix_long = false;
	int width = 0;

	while (*fmt)
	{
		if (*fmt != '%' && !format_modifiers)
		{
			vbe_draw_character(*fmt++);
			continue;
		}
		else if (*fmt == '%')
		{
			fmt++; // skip '%'
			prefix_long = false;
			width = 0;
		}

		switch(*fmt++)
		{
			/* Zero-padded width, honoured by %x only. */
			case '0': case '1': case '2': case '3': case '4':
			case '5': case '6': case '7': case '8': case '9':
				width = width * 10 + (*(fmt - 1) - '0');
				format_modifiers = true;
				break;

			case 'c':
				{
					int c = va_arg(args, int);
					vbe_draw_character((char)c);
				}
				format_modifiers = false;
				break;

			case 'l':
				prefix_long = true;
				format_modifiers = true;
				break;

			case 'd':
				if (prefix_long)
				{
					long int integer = va_arg(args, long int);
					int i = 0;
					char buffer_int[32]; /* Flawfinder: ignore */

					if (integer < 0)
						vbe_draw_character('-');

					do
					{
						int modulo10 = integer % 10;
						modulo10 = (modulo10 < 0) ? -modulo10 : modulo10;
						buffer_int[i++] = (char)('0' + modulo10);
						integer /= 10;
					} while (integer != 0);

					for (i = i - 1; i >= 0; i--)
						vbe_draw_character(buffer_int[i]);
				}
				else
				{
					int integer = va_arg(args, int);
					int i = 0;
					char buffer_int[16]; /* Flawfinder: ignore */

					if (integer < 0)
						vbe_draw_character('-');

					do
					{
						int modulo10 = integer % 10;
						modulo10 = (modulo10 < 0) ? -modulo10 : modulo10;
						buffer_int[i++] = (char)('0' + modulo10);
						integer /= 10;
					} while (integer != 0);

					for (i = i - 1; i >= 0; i--)
						vbe_draw_character(buffer_int[i]);
				}
				format_modifiers = false;
				break;

			case 'u':
				if (prefix_long)
				{
					unsigned long int integer =
						va_arg(args, unsigned long int);
					int i = 0;
					char buffer_long[32]; /* Flawfinder: ignore */

					do
					{
						unsigned int modulo10 = integer % 10;
						buffer_long[i++] = (char)('0' + modulo10);
						integer /= 10;
					} while (integer != 0);

					for (i = i - 1; i >= 0; i--)
						vbe_draw_character(buffer_long[i]);
				}
				else
				{
					unsigned int integer =
						va_arg(args, unsigned int);
					int i = 0;
					char buffer_long[16]; /* Flawfinder: ignore */

					do
					{
						unsigned int modulo10 = integer % 10;
						buffer_long[i++] = (char)('0' + modulo10);
						integer /= 10;
					} while (integer != 0);

					for (i = i - 1; i >= 0; i--)
						vbe_draw_character(buffer_long[i]);
				}
				format_modifiers = false;
				break;

			case 'p':
				vbe_draw_character('0');
				vbe_draw_character('x');
				print_hex((unsigned long int)(uintptr_t)va_arg(args, void *), 0);
				format_modifiers = false;
				break;

			case 'x':
				{
					unsigned long int number;

					if (prefix_long)
						number = va_arg(args, unsigned long int);
					else
						number = va_arg(args, unsigned int);

					print_hex(number, width > 16 ? 16 : width);
				}
				format_modifiers = false;
				break;

			case 's':
				{
					char *s = va_arg(args, char *);

					if (s == NULL)
					{
						vbe_draw_character('(');
						vbe_draw_character('n');
						vbe_draw_character('u');
						vbe_draw_character('l');
						vbe_draw_character('l');
						vbe_draw_character(')');
					}
					else
					{
						while (*s)
							vbe_draw_character(*s++);
					}
				}
				format_modifiers = false;
				break;

			case 'n':
				vbe_draw_character('%');
				vbe_draw_character('n');
				format_modifiers = false;
				break;

			case '%':
				vbe_draw_character('%');
				format_modifiers = false;
				break;

			default:
				vbe_draw_character('%');
				vbe_draw_character(*(fmt - 1));
				format_modifiers = false;
				break;

		}
	}
}

void
vbe_console_write(const char *s, size_t len)
{
	uint32_t flags = spinlock_lock_irqsave(&console_lock);

	for (size_t i = 0; i < len; i++)
	{
		vbe_draw_character(s[i]);
	}

	spinlock_unlock_irqrestore(&console_lock, flags);
}

void
vbe_console_format(const char *fmt, ...)
{
	va_list args;
	uint32_t flags = spinlock_lock_irqsave(&console_lock);


	va_start(args, fmt);
	__vprintf(fmt, args);
	va_end(args);

	spinlock_unlock_irqrestore(&console_lock, flags);
}
