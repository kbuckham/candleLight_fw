/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 Marc Kleine-Budde <kernel@pengutronix.de>
 * Copyright (c) 2016 Hubert Denkmair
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
 *
 */

#include "board.h"
#include "can_common.h"
#include "can_drv.h"
#include "host_frame.h"
#include "led.h"
#include "timer.h"
#include "usbd_gs_can.h"

#define CAN_ERROR_WARNING_THRESHOLD	 96
#define CAN_ERROR_PASSIVE_THRESHOLD	 128
#define CAN_BUS_OFF_THRESHOLD		 256

#define CAN_BUS_OFF_RESTART_DELAY_MS 100

#ifndef CONFIG_CANFD
const struct gs_device_bt_const_extended CAN_btconst_ext;
const struct gs_device_tdc_const CAN_tdc_const;
#endif

#ifndef CONFIG_CAN_FILTER
const struct gs_device_filter_info CAN_filter_info;
#endif

bool can_check_bittiming_ok(const struct can_bittiming_const *btc,
							const struct gs_device_bittiming *timing)
{
	const uint32_t tseg1 = timing->prop_seg + timing->phase_seg1;

	if (tseg1 < btc->tseg1_min ||
		tseg1 > btc->tseg1_max ||
		timing->phase_seg2 < btc->tseg2_min ||
		timing->phase_seg2 > btc->tseg2_max ||
		timing->sjw > btc->sjw_max ||
		timing->brp < btc->brp_min ||
		timing->brp > btc->brp_max)
		return false;

	return true;
}

void can_set_bittiming(struct can_channel *channel, const struct gs_device_bittiming *bt)
{
	channel->flags |= CAN_CHANNEL_FLAG_BITTIMING_SET;

	channel->bittiming = *bt;
}

bool can_check_feature_ok(const can_data_t *channel,
						  const uint32_t feature)
{
	if (!IS_ENABLED(CONFIG_CANFD))
		return true;

	/* TDC requires TDC parameters to be set */
	if (feature & GS_CAN_FEATURE_TDC &&
		!(channel->flags & CAN_CHANNEL_FLAG_TDC_SET)) {
		return false;
	}

	return true;
}

#ifdef CONFIG_CANFD
void can_set_data_bittiming(struct can_channel *channel, const struct gs_device_bittiming *bt)
{
	channel->flags |= CAN_CHANNEL_FLAG_DATA_BITTIMING_SET;

	channel->data_bittiming = *bt;
}

bool can_check_tdc_ok(const struct gs_device_tdc_const *tdc_const,
					  const struct gs_device_tdc *tdc)
{
	if (tdc->tdcv < tdc_const->tdcv_min || tdc->tdcv > tdc_const->tdcv_max ||
		tdc->tdco < tdc_const->tdco_min || tdc->tdco > tdc_const->tdco_max ||
		tdc->tdcf < tdc_const->tdcf_min || tdc->tdcf > tdc_const->tdcf_max)
		return false;

	const uint32_t mode = tdc->mode & (GS_CAN_TDC_MODE_OFF | GS_CAN_TDC_MODE_AUTO | GS_CAN_TDC_MODE_MANUAL);

	/* one of OFF, AUTO or MANUAL must be active */
	if (!mode || mode & (mode - 1))
		return false;

	if (tdc->tdcv) {
		/* TDCV is incompatible with AUTO */
		if (mode & GS_CAN_TDC_MODE_AUTO) {
			return false;
		}
	} else {
		/* MANUAL requires TDCV */
		if (mode & GS_CAN_TDC_MODE_MANUAL) {
			return false;
		}
	}

	/* TDCO is mandatory for AUTO or MANUAL */
	if ((mode & GS_CAN_TDC_MODE_AUTO || mode & GS_CAN_TDC_MODE_MANUAL) &&
		!tdc->tdco) {
		return false;
	}

	return true;
}

void can_set_tdc(struct can_channel *channel, const struct gs_device_tdc *tdc)
{
	channel->flags |= CAN_CHANNEL_FLAG_TDC_SET;

	channel->tdc = *tdc;
}

void can_get_device_tdc(const struct can_channel *channel, struct gs_device_tdc *tdc)
{
	if (tdc->mode == GS_CAN_TDC_MODE_OFF) {
		*tdc = (struct gs_device_tdc){
			.mode = GS_CAN_TDC_MODE_OFF
		};
	} else {
		*tdc = channel->tdc;
		can_drv_get_device_tdc(channel, tdc);
	}
}

static void can_clear_tdc(can_data_t *channel)
{
	channel->tdc = (struct gs_device_tdc){ 0 };
}

static void can_calc_tdco(can_data_t *channel)
{
	/* host configured a TDC mode, skip TDCO calculation */
	if (channel->feature & GS_CAN_FEATURE_TDC) {
		return;
	}

	struct gs_device_tdc *tdc = &channel->tdc;
	tdc->mode = GS_CAN_TDC_MODE_OFF;

	/* TDC is only needed for CAN_FD */
	if (!(channel->feature & GS_CAN_FEATURE_FD)) {
		return;
	}

	/* host has not configured a TDC */
	const struct gs_device_bittiming *dbt = &channel->data_bittiming;
	const struct gs_device_tdc_const *tdc_const = &CAN_tdc_const;

	if (!(dbt->brp == 1 || dbt->brp == 2)) {
		return;
	}

	const uint32_t sample_point_in_tc = (1 + dbt->prop_seg + dbt->phase_seg1) * dbt->brp;
	if (sample_point_in_tc < tdc_const->tdco_min) {
		return;
	}

	tdc->tdco = min(sample_point_in_tc, tdc_const->tdco_max);
	tdc->mode = GS_CAN_TDC_MODE_AUTO;
}
#else
static inline void can_clear_tdc(can_data_t __maybe_unused *channel)
{
}

static inline void can_calc_tdco(can_data_t __maybe_unused *channel)
{
}
#endif

#ifdef CONFIG_CAN_FILTER
bool can_check_filter_ok(const struct gs_device_filter *filter)
{
	return filter->info.dev == CAN_filter_info.dev;
}
#endif

bool can_is_enabled(const struct can_channel *channel)
{
	return channel->state < GS_CAN_STATE_STOPPED;
}

void can_enable(struct can_channel *channel, const uint32_t feature)
{
	can_cancel_resume(channel);
	led_set_mode(&channel->leds, LED_MODE_NORMAL);

	channel->run++;
	channel->report_owed = 0;
	channel->bus_off_restart = CAN_CHANNEL_BUS_OFF_RESTART_DISABLED;
	channel->bus_off_recovering = false;
	channel->feature = feature;
	channel->state = GS_CAN_STATE_ERROR_ACTIVE;
	can_calc_tdco(channel);

	board_phy_power_set(channel, true);
	can_drv_enable(channel);

	/* don't report an overflow from before this session */
	can_drv_rx_overflow(channel);
	channel->rx_overflow = false;
}

void can_disable(USBD_GS_CAN_HandleTypeDef *hcan, struct can_channel *channel)
{
	channel->session++;
	channel->run++;
	can_cancel_resume(channel);
	can_drv_disable(channel);
	board_phy_power_set(channel, false);

	usbd_gs_can_purge_from_host_list_by_channel(hcan, channel);
	usbd_gs_can_purge_to_host_list_by_channel(hcan, channel);

	can_clear_tdc(channel);
	channel->bus_off_restart = CAN_CHANNEL_BUS_OFF_RESTART_DISABLED;
	channel->bus_off_recovering = false;
	channel->report_owed = 0;
	channel->state = GS_CAN_STATE_STOPPED;
	channel->flags = 0;
	channel->feature = 0;

	led_set_mode(&channel->leds, LED_MODE_OFF);
}

#ifdef CONFIG_CAN_RESUME
/*
 * USB suspend pauses a running channel: it goes off the bus, but the frames
 * queued in both directions are kept, including the TX echoes the host is
 * waiting for (a host such as Nightrider holds a TX slot per echo). On USB
 * resume (same session) can_resume() restarts the channel with the same
 * settings, the queued TX frames are sent and the echoes delivered.
 *
 * Any mode request from the host cancels the pending restart, and a USB
 * reset stops the channel and purges its queues (USBD_GS_CAN_DeInit()).
 *
 * Runs in the USB interrupt.
 */
void can_suspend(USBD_GS_CAN_HandleTypeDef __maybe_unused *hcan, struct can_channel *channel)
{
	/* A second suspend without a resume in between keeps the saved state. */
	if (!can_is_enabled(channel)) {
		return;
	}

	channel->resume.feature = channel->feature;
	channel->resume.flags = channel->flags;
	channel->resume.state = channel->state;
	channel->resume.report_owed = channel->report_owed;
#ifdef CONFIG_CANFD
	channel->resume.tdc = channel->tdc;
#endif

	channel->run++;
	can_drv_disable(channel);
	board_phy_power_set(channel, false);
	channel->bus_off_restart = CAN_CHANNEL_BUS_OFF_RESTART_DISABLED;
	channel->bus_off_recovering = false;
	channel->report_owed = 0;
	channel->state = GS_CAN_STATE_STOPPED;
	led_set_mode(&channel->leds, LED_MODE_OFF);

	channel->resume.pending = true;
}

/* Runs in the USB interrupt. */
void can_resume(struct can_channel *channel)
{
	if (!channel->resume.pending) {
		return;
	}

	/* bittiming and data_bittiming are unchanged */
	channel->flags = channel->resume.flags;
#ifdef CONFIG_CANFD
	channel->tdc = channel->resume.tdc;
#endif
	can_enable(channel, channel->resume.feature);

	/*
	 * Carry on from what the host has been told: status frames still owed
	 * are sent, and a channel the host knows as bus-off reports "restarted"
	 * once the controller is seen out of bus-off.
	 */
	channel->state = channel->resume.state;
	channel->report_owed = channel->resume.report_owed;
}
#else
/* Upstream behaviour: stop the channel on suspend, nothing on resume. */
void can_suspend(USBD_GS_CAN_HandleTypeDef *hcan, struct can_channel *channel)
{
	can_disable(hcan, channel);
}

void can_resume(struct can_channel __maybe_unused *channel)
{
}
#endif

void can_cancel_resume(struct can_channel *channel)
{
	channel->resume.pending = false;
}

/* Frames from the host are only taken for a running or paused channel. */
bool can_accepts_from_host(const struct can_channel *channel)
{
	return can_is_enabled(channel) || channel->resume.pending;
}

/*
 * CAN_SendFrame() and CAN_ReceiveFrame() run in the main loop and hold a
 * frame outside any list while they talk to the controller. If the USB
 * interrupt stops the channel meanwhile (can_disable() purges its queues),
 * the frame belongs to a session that is gone: return it to the pool
 * instead of queueing it into the next session.
 */
void CAN_SendFrame(USBD_GS_CAN_HandleTypeDef *hcan, can_data_t *channel)
{
	struct gs_host_frame_object *frame_object;

	/* stopped or paused: keep the frames queued, don't touch the controller */
	if (!can_is_enabled(channel)) {
		return;
	}

	bool was_irq_enabled = disable_irq();
	frame_object = list_first_entry_or_null(&channel->list_from_host,
											struct gs_host_frame_object,
											list);
	if (!frame_object) {
		restore_irq(was_irq_enabled);
		return;
	}

	list_del(&frame_object->list);
	const uint32_t session = channel->session;
	restore_irq(was_irq_enabled);

	struct gs_host_frame *frame = &frame_object->frame;
	const bool sent = can_send(channel, frame);

	if (sent) {
		// Echo sent frame back to host
		frame->reserved = 0x0;
		if (IS_ENABLED(CONFIG_CANFD) && frame->flags & GS_CAN_FLAG_FD)
			frame->canfd_ts->timestamp_us = timer_get();
		else
			frame->classic_can_ts->timestamp_us = timer_get();
	}

	was_irq_enabled = disable_irq();
	if (channel->session != session) {
		list_add_tail(&frame_object->list, &hcan->list_frame_pool);
	} else if (sent) {
		list_add_tail(&frame_object->list, &hcan->list_to_host);
	} else {
		list_add(&frame_object->list, &channel->list_from_host);
	}
	restore_irq(was_irq_enabled);

	if (sent) {
		led_indicate_trx(&channel->leds, LED_TX);
	}
}

void CAN_ReceiveFrame(USBD_GS_CAN_HandleTypeDef *hcan, can_data_t *channel)
{
	struct gs_host_frame_object *frame_object;

	if (can_is_enabled(channel) && can_drv_rx_overflow(channel)) {
		channel->rx_overflow = true;
		channel->rx_overflows++;
	}

	if (!can_is_rx_pending(channel)) {
		return;
	}

	const uint32_t session = READ_ONCE(channel->session);

	frame_object = gs_host_frame_object_get_locked(hcan);
	if (!frame_object) {
		return;
	}

	struct gs_host_frame *frame = &frame_object->frame;

	if (!can_receive(channel, frame)) {
		list_add_tail_locked(&frame_object->list, &hcan->list_frame_pool);
		return;
	}

	frame->echo_id = GS_HOST_FRAME_ECHO_ID_RX; // not an echo frame
	frame->reserved = 0;

	// Tell the host that frames were lost before this one
	if (channel->rx_overflow) {
		frame->flags |= GS_CAN_FLAG_OVERFLOW;
		channel->rx_overflow = false;
	}

	bool was_irq_enabled = disable_irq();
	if (channel->session != session) {
		list_add_tail(&frame_object->list, &hcan->list_frame_pool);
		restore_irq(was_irq_enabled);
		return;
	}
	list_add_tail(&frame_object->list, &hcan->list_to_host);
	restore_irq(was_irq_enabled);

	led_indicate_trx(&channel->leds, LED_RX);
}

void can_get_device_state(const struct can_channel *channel, struct gs_device_state *state)
{
	can_drv_get_device_state(channel, state);
}

static void can_prepare_error_frame(const struct can_channel *channel,
									struct gs_host_frame *frame)

{
	frame->echo_id = GS_HOST_FRAME_ECHO_ID_RX;
	frame->can_id = CAN_ERR_FLAG;
	frame->can_dlc = CAN_ERR_DLC;
	frame->channel = can_channel_get_nr(channel);
	frame->flags = 0;
	frame->reserved = 0;
	*frame->classic_can = (struct classic_can){ 0 };

	frame->classic_can_ts->timestamp_us = timer_get();
}

enum gs_can_state can_err_to_state(const uint16_t err)
{
	if (err < CAN_ERROR_WARNING_THRESHOLD)
		return GS_CAN_STATE_ERROR_ACTIVE;
	if (err < CAN_ERROR_PASSIVE_THRESHOLD)
		return GS_CAN_STATE_ERROR_WARNING;
	if (err < CAN_BUS_OFF_THRESHOLD)
		return GS_CAN_STATE_ERROR_PASSIVE;

	return GS_CAN_STATE_BUS_OFF;
}

uint8_t gs_can_tx_state_to_frame(const enum gs_can_state state)
{
	switch (state) {
		case GS_CAN_STATE_ERROR_ACTIVE:
			return CAN_ERR_CRTL_ACTIVE;
		case GS_CAN_STATE_ERROR_WARNING:
			return CAN_ERR_CRTL_TX_WARNING;
		case GS_CAN_STATE_ERROR_PASSIVE:
			return CAN_ERR_CRTL_TX_PASSIVE;
		default:
			return 0;
	}
}

uint8_t gs_can_rx_state_to_frame(const enum gs_can_state state)
{
	switch (state) {
		case GS_CAN_STATE_ERROR_ACTIVE:
			return CAN_ERR_CRTL_ACTIVE;
		case GS_CAN_STATE_ERROR_WARNING:
			return CAN_ERR_CRTL_RX_WARNING;
		case GS_CAN_STATE_ERROR_PASSIVE:
			return CAN_ERR_CRTL_RX_PASSIVE;
		default:
			return 0;
	}
}

void can_lec_error_to_frame(struct gs_host_frame *frame, const uint8_t lec)
{
	switch (lec) {
		case CAN_LEC_STUFF_ERROR:
			frame->classic_can->data[2] |= CAN_ERR_PROT_STUFF;
			break;
		case CAN_LEC_FORM_ERROR:
			frame->classic_can->data[2] |= CAN_ERR_PROT_FORM;
			break;
		case CAN_LEC_ACK_ERROR:
			frame->can_id |= CAN_ERR_ACK;
			break;
		case CAN_LEC_REC_ERROR:
			frame->classic_can->data[2] |= CAN_ERR_PROT_BIT1;
			break;
		case CAN_LEC_DOM_ERROR:
			frame->classic_can->data[2] |= CAN_ERR_PROT_BIT0;
			break;
		case CAN_LEC_CRC_ERROR:
			frame->classic_can->data[3] |= CAN_ERR_PROT_LOC_CRC_SEQ;
			break;
		default:
			break;
	}
}

/*
 * Status frames, bus-off recovery and the USB interrupt
 *
 * CAN_HandleError() runs in the main loop. The USB interrupt can stop
 * (can_disable(): new session, queues purged), pause (can_suspend()) or
 * restart (can_enable()) the channel at any point in it; each of those bumps
 * channel->run. So the main loop reads the controller first and then commits
 * what it found (new state, recovery due) with interrupts off, only if
 * channel->run is unchanged: a stopped or paused channel is never marked
 * bus-off, scheduled for recovery or restarted by a stale reading.
 *
 * A state change owes the host a status frame. If the frame pool is empty
 * it stays owed (channel->report_owed) and is sent once a frame is free;
 * the recovery itself doesn't wait for it. Owed frames go out in the order
 * the events happen: bus-off, restarted, then the state at that time. A new
 * bus-off supersedes everything still owed, so the last frame the host gets
 * always matches the controller.
 *
 * Bus-off recovery: a controller halted in bus-off is restarted (after
 * CAN_BUS_OFF_RESTART_DELAY_MS, or when the host asks). It then works
 * through the recovery sequence itself, which can take long (129 x 11
 * recessive bits: about 140 ms at 10 kbit/s) or forever (bus held
 * dominant). "Restarted" is reported when the controller is seen leaving
 * bus-off, not when the restart is issued, and leaving bus-off cancels any
 * restart still pending. A controller that is already recovering (e.g.
 * after a USB resume) is never restarted, which would only start the
 * sequence over.
 */

/*
 * Queue a status frame for the host if the channel is still in the session
 * and run it was prepared for, and mark `owed` as paid; otherwise return the
 * frame to the pool.
 */
static void can_queue_status_frame(USBD_GS_CAN_HandleTypeDef *hcan,
								   struct can_channel *channel,
								   struct gs_host_frame_object *frame_object,
								   uint32_t session, uint32_t run, uint8_t owed)
{
	bool was_irq_enabled = disable_irq();
	if (channel->session != session || channel->run != run) {
		list_add_tail(&frame_object->list, &hcan->list_frame_pool);
	} else {
		list_add_tail(&frame_object->list, &hcan->list_to_host);
		channel->report_owed &= (uint8_t)~owed;
	}
	restore_irq(was_irq_enabled);
}

static void can_handle_bus_error(USBD_GS_CAN_HandleTypeDef *hcan, struct can_channel *channel,
								 uint32_t session, uint32_t run)
{
	struct gs_host_frame_object *frame_object = gs_host_frame_object_get_locked(hcan);
	if (!frame_object)
		return;

	struct gs_host_frame *frame = &frame_object->frame;

	can_prepare_error_frame(channel, frame);
	bool handled = can_drv_handle_bus_error(channel, frame);
	if (handled) {
		can_queue_status_frame(hcan, channel, frame_object, session, run, 0);
	} else {
		list_add_locked(&frame_object->list, &hcan->list_frame_pool);
	}
}

static bool can_bus_error_pending(const struct can_channel *channel)
{
	if (!(channel->feature & GS_CAN_FEATURE_BERR_REPORTING)) {
		return false;
	}

	return can_drv_bus_error_pending(channel);
}

bool can_check_bus_off_recovery_ok(const struct can_channel *channel)
{
	return channel->feature & GS_CAN_FEATURE_BUS_OFF_RECOVERY &&
		   channel->state == GS_CAN_STATE_BUS_OFF;
}

void can_schedule_bus_off_recovery(struct can_channel *channel, const uint32_t delay_ms)
{
	channel->bus_off_restart = HAL_GetTick() + delay_ms;

	if (channel->bus_off_restart == CAN_CHANNEL_BUS_OFF_RESTART_DISABLED)
		channel->bus_off_restart++;
}

/* Send the owed status frame `owed` (one CAN_REPORT_* bit), if a frame is free. */
static void can_report(USBD_GS_CAN_HandleTypeDef *hcan, struct can_channel *channel,
					   uint32_t session, uint32_t run, uint8_t owed)
{
	struct gs_host_frame_object *frame_object = gs_host_frame_object_get_locked(hcan);
	if (!frame_object)
		return; /* still owed */

	struct gs_host_frame *frame = &frame_object->frame;
	can_prepare_error_frame(channel, frame);

	if (owed == CAN_REPORT_BUS_OFF) {
		frame->can_id |= CAN_ERR_BUSOFF;
	} else if (owed == CAN_REPORT_RESTARTED) {
		frame->can_id |= CAN_ERR_RESTARTED;
	} else {
		/* the state now; never bus-off (that clears CAN_REPORT_STATE) */
		frame->can_id |= CAN_ERR_CRTL | CAN_ERR_CNT;
		can_drv_handle_state_change(channel, frame);
		can_drv_handle_bus_error(channel, frame);
	}

	can_queue_status_frame(hcan, channel, frame_object, session, run, owed);
}

/*
 * Commit the controller state just read: the new state, the status frames
 * owed, and the bus-off recovery (see above). Committed only if the channel
 * is still in the run read at the start of CAN_HandleError().
 */
static void can_update_state(struct can_channel *channel, uint32_t run)
{
	if (!can_is_enabled(channel))
		return;

	const enum gs_can_state new_state = can_drv_get_state(channel);

	bool was_irq_enabled = disable_irq();
	if (channel->run != run || !can_is_enabled(channel)) {
		restore_irq(was_irq_enabled);
		return;
	}

	if (new_state == GS_CAN_STATE_BUS_OFF) {
		if (channel->state != GS_CAN_STATE_BUS_OFF) {
			channel->state = GS_CAN_STATE_BUS_OFF;
			channel->report_owed = CAN_REPORT_BUS_OFF;
			channel->bus_off_recovering = false;
		} else if (channel->bus_off_recovering && can_drv_bus_off_halted(channel)) {
			/*
			 * Halted again after a restart: it recovered and went
			 * bus-off again between two reads. Report the new
			 * bus-off: a host that handles recovery itself needs
			 * it to ask for another restart.
			 */
			channel->report_owed = CAN_REPORT_BUS_OFF;
			channel->bus_off_recovering = false;
		}

		/* host is not taking care of CAN bus off recovery */
		if (!(channel->feature & GS_CAN_FEATURE_BUS_OFF_RECOVERY) &&
			channel->bus_off_restart == CAN_CHANNEL_BUS_OFF_RESTART_DISABLED &&
			can_drv_bus_off_halted(channel))
			can_schedule_bus_off_recovery(channel, CAN_BUS_OFF_RESTART_DELAY_MS);
	} else {
		/* out of bus-off: a pending restart would hit a working controller */
		channel->bus_off_restart = CAN_CHANNEL_BUS_OFF_RESTART_DISABLED;
		channel->bus_off_recovering = false;

		if (channel->state == GS_CAN_STATE_BUS_OFF)
			channel->report_owed |= CAN_REPORT_RESTARTED | CAN_REPORT_STATE;
		else if (channel->state != new_state)
			channel->report_owed |= CAN_REPORT_STATE;

		channel->state = new_state;
	}
	restore_irq(was_irq_enabled);
}

static bool can_bus_off_recovery_pending(const struct can_channel *channel)
{
	if (channel->bus_off_restart == CAN_CHANNEL_BUS_OFF_RESTART_DISABLED)
		return false;

	const uint32_t now = HAL_GetTick();

	return time_after(now, channel->bus_off_restart);
}

/*
 * Restart the controller if the recovery is still due in this run and the
 * controller, as just read, is still halted in bus-off. The restart is
 * reported once the controller leaves bus-off (can_update_state()).
 */
static void can_bus_off_recover(struct can_channel *channel, uint32_t run)
{
	if (channel->run != run || !can_is_enabled(channel) ||
		!can_bus_off_recovery_pending(channel))
		return;

	if (channel->state != GS_CAN_STATE_BUS_OFF || !can_drv_bus_off_halted(channel)) {
		/* recovering or recovered already: nothing to restart */
		bool was_irq_enabled = disable_irq();
		if (channel->run == run)
			channel->bus_off_restart = CAN_CHANNEL_BUS_OFF_RESTART_DISABLED;
		restore_irq(was_irq_enabled);
		return;
	}

	/* the restart empties the RX FIFO: tell the host frames were lost */
	if (can_is_rx_pending(channel)) {
		channel->rx_overflow = true;
		channel->rx_overflows++;
	}

	can_drv_handle_bus_off_recovery(channel);

	bool was_irq_enabled = disable_irq();
	if (channel->run == run) {
		channel->bus_off_restart = CAN_CHANNEL_BUS_OFF_RESTART_DISABLED;
		channel->bus_off_recovering = true;
	}
	restore_irq(was_irq_enabled);
}

// If there are frames to receive, don't report any error frames. The
// best we can localize the errors to is "after the last successfully
// received frame", so wait until we get there. LEC will hold some error
// to report even if multiple pass by.
void CAN_HandleError(USBD_GS_CAN_HandleTypeDef *hcan, can_data_t *channel)
{
	/* before any check, so a stop or pause by the USB interrupt after it is caught */
	const uint32_t session = READ_ONCE(channel->session);
	const uint32_t run = READ_ONCE(channel->run);

	/*
	 * Received frames first (see above). But with the frame pool empty
	 * (the host isn't reading) they stay pending, and a bus-off must still
	 * be noticed and recovered: then update the state and recover, and
	 * only hold back the status frames (there's no frame for them anyway;
	 * bus errors seen meanwhile are not reported). Reading the status
	 * consumes the last error code (both drivers), so it is not read while
	 * received frames can still go out first.
	 */
	const bool rx_pending = can_is_rx_pending(channel);

	if (rx_pending && !list_empty_careful(&hcan->list_frame_pool)) {
		return;
	}

	can_drv_read_reg_status(channel);
	can_update_state(channel, run);

	if (rx_pending) {
		/* no reports until the received frames are out */
	} else if (channel->report_owed & CAN_REPORT_BUS_OFF) {
		can_report(hcan, channel, session, run, CAN_REPORT_BUS_OFF);
	} else if (channel->report_owed & CAN_REPORT_RESTARTED) {
		can_report(hcan, channel, session, run, CAN_REPORT_RESTARTED);
	} else if (channel->report_owed & CAN_REPORT_STATE) {
		can_report(hcan, channel, session, run, CAN_REPORT_STATE);
	} else if (channel->state != GS_CAN_STATE_BUS_OFF && can_bus_error_pending(channel)) {
		/*
		 * Not while bus-off: during the recovery sequence the M_CAN
		 * sets LEC to Bit0Error for each 11 recessive bits it sees,
		 * which is progress, not an error. The read that sees it leave
		 * bus-off owes RESTARTED, so it doesn't get here either.
		 */
		can_handle_bus_error(hcan, channel, session, run);
	}

	if (!can_bus_off_recovery_pending(channel)) {
		return;
	}

#ifdef CONFIG_M_CAN
	/*
	 * The recovery restarts the controller. Keep host requests out
	 * meanwhile, so the run can't change between the check in
	 * can_bus_off_recover() and the restart: a stale recovery must not put
	 * a stopped or paused channel back on the bus. The M_CAN restart
	 * doesn't wait for the recovery sequence and its HAL waits are
	 * time-bounded, so USB is held off only briefly.
	 */
	usbd_gs_can_irq_mask();
	can_bus_off_recover(channel, run);
	usbd_gs_can_irq_unmask();
#else
	/*
	 * bxCAN restart waits without a timeout for bus sync; masking USB
	 * here would make a stuck bus also hang USB. Keep upstream
	 * behaviour: a host stop during the restart itself can still race it.
	 */
	can_bus_off_recover(channel, run);
#endif
}
