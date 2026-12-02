/*
 * Host test of the bus-off handling in src/can_common.c (the real file,
 * compiled against tests/can_recovery/mock). The CAN driver is replaced by
 * a model of the controller behaviour the firmware relies on. M_CAN:
 *
 * - On bus-off the controller sets INIT and stops (halted).
 * - Once INIT is cleared (start, or a restart from bus-off) it runs the
 *   recovery sequence itself, with BO still set, for `recovery_ms`
 *   (-1: forever, bus held dominant), then leaves bus-off.
 *
 * - During the recovery sequence it sets LEC to Bit0Error (5) for each 11
 *   recessive bits it sees. LEC is cleared on read.
 *
 * bxCAN (bxcan_model): bus-off halts it; the driver's restart resets the
 * whole peripheral, which clears bus-off at once.
 *
 * Each case drives CAN_HandleError() once per simulated millisecond, as the
 * main loop would, and checks the restarts issued and the status frames
 * sent to the host.
 *
 * Usage: tests/can_recovery/run.sh   (needs a host gcc; exits 1 on failure)
 *
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 AppLocation
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "can_common.h"
#include "can_drv.h"
#include "gs_usb.h"
#include "usbd_gs_can.h"

uint32_t mock_primask;
int mock_usb_irq_masked;

static uint32_t tick;
uint32_t HAL_GetTick(void) { return tick; }
uint32_t timer_get(void) { return tick * 1000; }

/* ---- controller model ---- */

#define PSR_BO	 BIT(0)
#define PSR_EP	 BIT(1)
#define PSR_EW	 BIT(2)
#define PSR_LEC_SHIFT 8
#define LEC_BIT0  5
#define CCCR_INIT BIT(0)

static struct {
	bool bo;
	bool init;
	int recovery_ms;	/* length of the recovery sequence; -1 forever */
	int recovery_left;	/* while recovering (bo && !init) */
	enum gs_can_state err;	/* when not bus-off */
	int lec;		/* last error code, cleared on read */
	int restarts;		/* can_drv_handle_bus_off_recovery() calls */
	int healthy_restarts;	/* ... on a controller not halted in bus-off */
	void (*on_read)(void);	/* "USB interrupt" right after a status read */
} hw;

static bool bxcan_model;

static void hw_reset(int recovery_ms)
{
	memset(&hw, 0, sizeof(hw));
	hw.init = true;
	hw.recovery_ms = recovery_ms;
	hw.err = GS_CAN_STATE_ERROR_ACTIVE;
}

/* the controller goes bus-off and halts */
static void hw_bus_off(void)
{
	hw.bo = true;
	hw.init = true;
}

static void hw_clear_init(void)
{
	hw.init = false;
	if (hw.bo && bxcan_model) {
		hw.bo = false;	/* peripheral reset */
		hw.err = GS_CAN_STATE_ERROR_ACTIVE;
	} else if (hw.bo) {
		hw.recovery_left = hw.recovery_ms;
	}
}

static void hw_step(void)
{
	if (hw.bo && !hw.init && hw.recovery_left != 0)
		hw.lec = LEC_BIT0;	/* recovery progress */
	if (hw.bo && !hw.init && hw.recovery_left > 0 && --hw.recovery_left == 0) {
		hw.bo = false;
		hw.err = GS_CAN_STATE_ERROR_ACTIVE;
	}
}

void can_drv_read_reg_status(struct can_channel *channel)
{
	uint32_t psr = 0;

	if (hw.bo)
		psr |= PSR_BO;
	else if (hw.err == GS_CAN_STATE_ERROR_PASSIVE)
		psr |= PSR_EP;
	else if (hw.err == GS_CAN_STATE_ERROR_WARNING)
		psr |= PSR_EW;

	psr |= (uint32_t)hw.lec << PSR_LEC_SHIFT;
	hw.lec = 0;

	channel->reg_status.psr = psr;
	channel->reg_status.cccr = hw.init ? CCCR_INIT : 0;

	if (hw.on_read) {
		void (*f)(void) = hw.on_read;
		hw.on_read = NULL;
		f();
	}
}

enum gs_can_state can_drv_get_state(const struct can_channel *channel)
{
	const uint32_t psr = channel->reg_status.psr;

	if (psr & PSR_BO)
		return GS_CAN_STATE_BUS_OFF;
	if (psr & PSR_EP)
		return GS_CAN_STATE_ERROR_PASSIVE;
	if (psr & PSR_EW)
		return GS_CAN_STATE_ERROR_WARNING;
	return GS_CAN_STATE_ERROR_ACTIVE;
}

/* as src/can/m_can.c and src/can/bxcan.c */
bool can_drv_bus_off_halted(const struct can_channel *channel)
{
	if (bxcan_model)
		return channel->reg_status.psr & PSR_BO;
	return (channel->reg_status.psr & PSR_BO) && (channel->reg_status.cccr & CCCR_INIT);
}

void can_drv_handle_bus_off_recovery(struct can_channel __maybe_unused *channel)
{
	if (mock_usb_irq_masked <= 0) {
		printf("FAIL: restart with the USB interrupt not masked\n");
		exit(1);
	}
	hw.restarts++;
	if (!(hw.bo && hw.init))
		hw.healthy_restarts++;
	hw.init = true;
	hw_clear_init();
}

void can_drv_enable(struct can_channel __maybe_unused *channel) { hw_clear_init(); }
void can_drv_disable(struct can_channel __maybe_unused *channel) { hw.init = true; }
bool can_drv_rx_overflow(struct can_channel __maybe_unused *channel) { return false; }
static uint32_t snapshot_lec(const struct can_channel *channel)
{
	return (channel->reg_status.psr >> PSR_LEC_SHIFT) & 7;
}

/* as src/can/m_can.c: LEC 1..6 is an error */
bool can_drv_bus_error_pending(const struct can_channel *channel)
{
	const uint32_t lec = snapshot_lec(channel);
	return lec != 0 && lec != 7;
}

bool can_drv_handle_bus_error(const struct can_channel *channel, struct gs_host_frame *frame)
{
	if (!can_drv_bus_error_pending(channel))
		return false;
	frame->can_id |= CAN_ERR_PROT | CAN_ERR_BUSERROR;
	return true;
}
void can_drv_handle_state_change(const struct can_channel __maybe_unused *channel,
								 struct gs_host_frame __maybe_unused *frame) { }
void can_drv_get_device_state(const struct can_channel __maybe_unused *channel,
							  struct gs_device_state __maybe_unused *state) { }
void can_drv_get_device_tdc(const struct can_channel __maybe_unused *channel,
							struct gs_device_tdc __maybe_unused *tdc) { }

static bool rx_pending;
bool can_is_rx_pending(can_data_t __maybe_unused *channel) { return rx_pending; }
bool can_receive(can_data_t __maybe_unused *channel, struct gs_host_frame __maybe_unused *f) { return false; }
bool can_send(can_data_t __maybe_unused *channel, struct gs_host_frame __maybe_unused *f) { return false; }
const struct gs_device_tdc_const CAN_tdc_const;
void led_set_mode(led_data_t __maybe_unused *leds, led_mode_t __maybe_unused mode) { }
void led_indicate_trx(led_data_t __maybe_unused *leds, led_num_t __maybe_unused num) { }

/* ---- USB class side ---- */

static USBD_GS_CAN_HandleTypeDef hcan;
static can_data_t *ch;
static struct list_head held;	/* frames kept from the pool (empty-pool cases) */

static void purge_to_host(void)
{
	struct gs_host_frame_object *f, *n;
	list_for_each_entry_safe(f, n, &hcan.list_to_host, list) {
		list_del(&f->list);
		list_add_tail(&f->list, &hcan.list_frame_pool);
	}
}

void usbd_gs_can_purge_from_host_list_by_channel(USBD_GS_CAN_HandleTypeDef __maybe_unused *h,
												 struct can_channel __maybe_unused *c) { }
void usbd_gs_can_purge_to_host_list_by_channel(USBD_GS_CAN_HandleTypeDef __maybe_unused *h,
											   const struct can_channel __maybe_unused *c)
{
	purge_to_host();
}

/* status frames the host got, in order: 'B'us-off, 'R'estarted, 'S'tate, bus 'E'rror */
static char sent[256];
static size_t nsent;

/* a host that handles recovery itself and asks once per bus-off frame */
static bool host_requests_on_bus_off;
static bool host_request_due;

static void deliver(void)
{
	struct gs_host_frame_object *f, *n;
	list_for_each_entry_safe(f, n, &hcan.list_to_host, list) {
		const uint32_t id = f->frame.can_id;
		char c = '?';
		if (id & CAN_ERR_BUSOFF)
			c = 'B';
		else if (id & CAN_ERR_RESTARTED)
			c = 'R';
		else if (id & CAN_ERR_CRTL)
			c = 'S';
		else if (id & CAN_ERR_BUSERROR)
			c = 'E';
		if (c == 'B' && host_requests_on_bus_off)
			host_request_due = true;
		if (nsent < sizeof(sent) - 1)
			sent[nsent++] = c;
		list_del(&f->list);
		list_add_tail(&f->list, &hcan.list_frame_pool);
	}
}

static void hold_pool(void)
{
	struct gs_host_frame_object *f, *n;
	list_for_each_entry_safe(f, n, &hcan.list_frame_pool, list) {
		list_del(&f->list);
		list_add_tail(&f->list, &held);
	}
}

static void release_pool(void)
{
	struct gs_host_frame_object *f, *n;
	list_for_each_entry_safe(f, n, &held, list) {
		list_del(&f->list);
		list_add_tail(&f->list, &hcan.list_frame_pool);
	}
}

static void setup(int recovery_ms, uint32_t feature)
{
	bxcan_model = false;
	memset(&hcan, 0, sizeof(hcan));
	INIT_LIST_HEAD(&hcan.list_frame_pool);
	INIT_LIST_HEAD(&hcan.list_to_host);
	INIT_LIST_HEAD(&held);
	for (unsigned i = 0; i < CAN_QUEUE_SIZE; i++)
		list_add_tail(&hcan.msgbuf[i].list, &hcan.list_frame_pool);

	ch = &hcan.channels[0];
	ch->state = GS_CAN_STATE_STOPPED;
	hw_reset(recovery_ms);
	tick = 1000;
	rx_pending = false;
	nsent = 0;
	memset(sent, 0, sizeof(sent));
	host_requests_on_bus_off = false;
	host_request_due = false;
	mock_primask = 0;
	mock_usb_irq_masked = 0;

	can_enable(ch, feature);
}

/* the main loop, once per millisecond */
static void run_ms(int ms)
{
	while (ms-- > 0) {
		tick++;
		hw_step();
		CAN_HandleError(&hcan, ch);
		deliver();
		if (host_request_due) {	/* GS_USB_BREQ_BUS_OFF_RECOVERY */
			host_request_due = false;
			if (can_check_bus_off_recovery_ok(ch))
				can_schedule_bus_off_recovery(ch, 0);
		}
		if (mock_primask || mock_usb_irq_masked) {
			printf("FAIL: interrupts left masked\n");
			exit(1);
		}
	}
}

static int failures;

static void check(const char *name, int restarts, int healthy, const char *frames,
				  enum gs_can_state state)
{
	sent[nsent] = 0;
	const bool ok = hw.restarts == restarts && hw.healthy_restarts == healthy &&
					!strcmp(sent, frames) && ch->state == state;
	printf("%s %-58s restarts=%d healthy=%d frames=%-4s state=%d\n",
		   ok ? "ok  " : "FAIL", name, hw.restarts, hw.healthy_restarts, sent, ch->state);
	if (!ok) {
		printf("     expected restarts=%d healthy=%d frames=%s state=%d\n",
			   restarts, healthy, frames, state);
		failures++;
	}
}

static void usb_suspend(void) { can_suspend(&hcan, ch); }
static void usb_reset(void) { can_disable(&hcan, ch); }

int main(void)
{
	/* firmware recovery, normal speed: one restart, then B R S */
	setup(3, 0);
	run_ms(5);
	hw_bus_off();
	run_ms(99);
	check("bus-off, before the 100 ms restart delay", 0, 0, "B", GS_CAN_STATE_BUS_OFF);
	run_ms(10);
	check("bus-off, restarted, recovered", 1, 0, "BRS", GS_CAN_STATE_ERROR_ACTIVE);
	run_ms(1000);
	check("... no further restart", 1, 0, "BRS", GS_CAN_STATE_ERROR_ACTIVE);

	/* review item 2: slow recovery (10 kbit/s, ~142 ms) */
	setup(142, 0);
	run_ms(5);
	hw_bus_off();
	run_ms(110);
	check("slow recovery: restarted, still bus-off, no RESTARTED", 1, 0, "B", GS_CAN_STATE_BUS_OFF);
	run_ms(100);
	check("slow recovery: no second restart mid-sequence", 1, 0, "B", GS_CAN_STATE_BUS_OFF);
	run_ms(100);
	check("slow recovery: RESTARTED once it completes", 1, 0, "BRS", GS_CAN_STATE_ERROR_ACTIVE);

	/* review item 2: bus held dominant */
	setup(-1, 0);
	run_ms(5);
	hw_bus_off();
	run_ms(5000);
	check("persistent fault: one restart, never RESTARTED", 1, 0, "B", GS_CAN_STATE_BUS_OFF);

	/* review item 1: resume (start) while the controller is still bus-off */
	setup(4, 0);
	run_ms(5);
	hw_bus_off();
	usb_suspend();
	run_ms(50);
	can_resume(ch);		/* starts it: the controller recovers by itself */
	run_ms(500);
	check("resume from bus-off: no restart, B R S", 0, 0, "BRS", GS_CAN_STATE_ERROR_ACTIVE);

	/* review item 1: a pending restart is cancelled when bus-off ends */
	setup(3, 0);
	run_ms(5);
	hw_bus_off();
	run_ms(10);
	hw_clear_init();	/* recovers without our restart (e.g. a host START) */
	run_ms(300);
	check("bus-off ends before the delay: restart cancelled", 0, 0, "BRS",
		  GS_CAN_STATE_ERROR_ACTIVE);

	/*
	 * Recovered and went bus-off again while no status was read (RX
	 * pending, frames free: CAN_HandleError() leaves the status alone).
	 */
	setup(20, 0);
	run_ms(5);
	hw_bus_off();
	run_ms(102);
	check("bus-off again unseen: first restart issued", 1, 0, "B", GS_CAN_STATE_BUS_OFF);
	rx_pending = true;
	run_ms(25);		/* recovers unseen */
	hw_bus_off();		/* and halts again */
	rx_pending = false;
	run_ms(99);
	check("bus-off again unseen: reported again, not yet restarted", 1, 0, "BB",
		  GS_CAN_STATE_BUS_OFF);
	run_ms(30);
	check("bus-off again unseen: second restart, then R S", 2, 0, "BBRS",
		  GS_CAN_STATE_ERROR_ACTIVE);

	/* host-managed recovery */
	setup(3, GS_CAN_FEATURE_BUS_OFF_RECOVERY);
	run_ms(5);
	hw_bus_off();
	run_ms(1000);
	check("host-managed: no automatic restart", 0, 0, "B", GS_CAN_STATE_BUS_OFF);
	if (can_check_bus_off_recovery_ok(ch))
		can_schedule_bus_off_recovery(ch, 0);
	run_ms(10);
	check("host-managed: restart on request, then R S", 1, 0, "BRS", GS_CAN_STATE_ERROR_ACTIVE);

	/* host asks for a restart while the controller is already recovering */
	setup(200, GS_CAN_FEATURE_BUS_OFF_RECOVERY);
	run_ms(5);
	hw_bus_off();
	run_ms(5);
	can_schedule_bus_off_recovery(ch, 0);
	run_ms(5);
	can_schedule_bus_off_recovery(ch, 0);	/* recovering: not restarted again */
	run_ms(300);
	check("host-managed: repeated request while recovering", 1, 0, "BRS",
		  GS_CAN_STATE_ERROR_ACTIVE);

	/* USB interrupt between the status read and the commit */
	setup(3, 0);
	run_ms(5);
	hw_bus_off();
	hw.on_read = usb_suspend;
	run_ms(1000);
	check("suspend between read and commit: nothing committed", 0, 0, "",
		  GS_CAN_STATE_STOPPED);

	setup(3, 0);
	run_ms(5);
	hw_bus_off();
	hw.on_read = usb_reset;
	run_ms(1000);
	check("USB reset between read and commit: nothing committed", 0, 0, "",
		  GS_CAN_STATE_STOPPED);

	/* host stops the channel while a restart is pending */
	setup(3, 0);
	run_ms(5);
	hw_bus_off();
	run_ms(50);
	usb_reset();
	run_ms(1000);
	check("USB reset with a restart pending: no restart", 0, 0, "B", GS_CAN_STATE_STOPPED);

	/* empty frame pool: recovery still runs, reports follow in order */
	setup(3, 0);
	run_ms(5);
	hold_pool();
	hw_bus_off();
	run_ms(500);
	check("empty pool: restarted and recovered, nothing sent yet", 1, 0, "",
		  GS_CAN_STATE_ERROR_ACTIVE);
	release_pool();
	run_ms(10);
	check("empty pool: B R S once frames are free", 1, 0, "BRS", GS_CAN_STATE_ERROR_ACTIVE);

	/* empty pool and RX pending (host not reading): still recovers */
	setup(3, 0);
	run_ms(5);
	hold_pool();
	rx_pending = true;
	hw_bus_off();
	run_ms(500);
	check("empty pool, RX pending: restarted, reports held", 1, 0, "",
		  GS_CAN_STATE_ERROR_ACTIVE);
	if (!ch->rx_overflow) {
		printf("FAIL RX lost to the restart not flagged\n");
		failures++;
	}

	/* owed reports survive a USB suspend */
	setup(3, 0);
	run_ms(5);
	hold_pool();
	hw_bus_off();
	run_ms(200);		/* restarted and recovered; B R S owed */
	usb_suspend();
	run_ms(50);
	can_resume(ch);
	release_pool();
	run_ms(10);
	check("owed B R S kept over suspend/resume", 1, 0, "BRS", GS_CAN_STATE_ERROR_ACTIVE);

	/* host saw bus-off; recovers while suspended (restart on resume) */
	setup(3, 0);
	run_ms(5);
	hw_bus_off();
	run_ms(20);		/* B sent, restart not yet due */
	usb_suspend();
	run_ms(50);
	can_resume(ch);
	run_ms(20);
	check("bus-off told, resumed: R S, no extra restart", 0, 0, "BRS",
		  GS_CAN_STATE_ERROR_ACTIVE);

	/* bxCAN: restart clears bus-off at once */
	setup(0, 0);
	bxcan_model = true;
	run_ms(5);
	hw_bus_off();
	run_ms(110);
	check("bxCAN: one restart, B R S", 1, 0, "BRS", GS_CAN_STATE_ERROR_ACTIVE);

	/* bxCAN: bus-off again while no status was read */
	setup(0, 0);
	bxcan_model = true;
	run_ms(5);
	hw_bus_off();
	rx_pending = true;
	run_ms(110);		/* nothing read, nothing restarted */
	rx_pending = false;
	run_ms(1);
	check("bxCAN: bus-off seen late", 0, 0, "B", GS_CAN_STATE_BUS_OFF);
	run_ms(101);		/* restarted; recovered at once */
	rx_pending = true;
	hw_bus_off();		/* again, unseen */
	run_ms(5);
	rx_pending = false;
	run_ms(200);
	check("bxCAN: second bus-off reported, rescheduled, restarted", 2, 0, "BBRS",
		  GS_CAN_STATE_ERROR_ACTIVE);

	/* bxCAN, host-managed: the host's request is honoured */
	setup(0, GS_CAN_FEATURE_BUS_OFF_RECOVERY);
	bxcan_model = true;
	run_ms(5);
	hw_bus_off();
	run_ms(50);
	if (can_check_bus_off_recovery_ok(ch))
		can_schedule_bus_off_recovery(ch, 0);
	run_ms(5);
	check("bxCAN host-managed: restart on request", 1, 0, "BRS", GS_CAN_STATE_ERROR_ACTIVE);

	/* host-managed, a host that asks once per bus-off frame */
	setup(20, GS_CAN_FEATURE_BUS_OFF_RECOVERY);
	host_requests_on_bus_off = true;
	run_ms(5);
	hw_bus_off();
	run_ms(5);
	check("event-driven host: restart on the first bus-off", 1, 0, "B", GS_CAN_STATE_BUS_OFF);
	rx_pending = true;
	run_ms(25);		/* recovers unseen */
	hw_bus_off();		/* and halts again */
	rx_pending = false;
	run_ms(5);
	check("event-driven host: second bus-off reported, restarted", 2, 0, "BB",
		  GS_CAN_STATE_BUS_OFF);
	run_ms(30);
	check("event-driven host: R S after the second recovery", 2, 0, "BBRS",
		  GS_CAN_STATE_ERROR_ACTIVE);

	setup(-1, GS_CAN_FEATURE_BUS_OFF_RECOVERY);
	host_requests_on_bus_off = true;
	run_ms(5);
	hw_bus_off();
	run_ms(5000);
	check("event-driven host, bus held dominant: one restart, B only", 1, 0, "B",
		  GS_CAN_STATE_BUS_OFF);

	/* bus-error reporting on: recovery progress (LEC 5) isn't an error */
	setup(20, GS_CAN_FEATURE_BERR_REPORTING);
	run_ms(5);
	hw_bus_off();
	run_ms(300);
	check("bus errors on: recovery progress not reported", 1, 0, "BRS",
		  GS_CAN_STATE_ERROR_ACTIVE);
	hw.lec = LEC_BIT0;	/* a genuine bit error in normal operation */
	run_ms(2);
	check("bus errors on: the same code in normal operation is", 1, 0, "BRSE",
		  GS_CAN_STATE_ERROR_ACTIVE);

	if (failures) {
		printf("%d case(s) failed\n", failures);
		return 1;
	}
	printf("all cases passed\n");
	return 0;
}
