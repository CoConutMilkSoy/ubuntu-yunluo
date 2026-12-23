/* SPDX-License-Identifier: GPL-2.0-only */
/* Linux 7.4 cfg80211 adapter for the single-link SOC2_1X1. */
static int yunluo_add_key(struct wiphy *w, struct wireless_dev *d, int link,
			  u8 index, enum nl80211_key_type type, const u8 *mac,
			  struct key_params *params)
{
	if (!d->netdev || link > 0 || type == NL80211_KEYTYPE_PEERKEY)
		return -EOPNOTSUPP;
	return mtk_cfg_add_key(w, d->netdev, index, type == NL80211_KEYTYPE_PAIRWISE,
			       mac, params);
}

static int yunluo_get_key(struct wiphy *w, struct wireless_dev *d, int link,
			  u8 index, enum nl80211_key_type type, const u8 *mac,
			  void *cookie, void (*cb)(void *, struct key_params *))
{
	if (!d->netdev || link > 0 || type == NL80211_KEYTYPE_PEERKEY)
		return -EOPNOTSUPP;
	return mtk_cfg_get_key(w, d->netdev, index, type == NL80211_KEYTYPE_PAIRWISE,
			       mac, cookie, cb);
}

static int yunluo_del_key(struct wiphy *w, struct wireless_dev *d, int link,
			  u8 index, enum nl80211_key_type type, const u8 *mac)
{
	if (!d->netdev || link > 0 || type == NL80211_KEYTYPE_PEERKEY)
		return -EOPNOTSUPP;
	return mtk_cfg_del_key(w, d->netdev, index, type == NL80211_KEYTYPE_PAIRWISE, mac);
}

static int yunluo_set_default_mgmt_key(struct wiphy *w, struct wireless_dev *d,
				       int link, u8 index)
{
	if (!d->netdev || link > 0)
		return -EOPNOTSUPP;
	return mtk_cfg_set_default_mgmt_key(w, d->netdev, index);
}

static int yunluo_set_default_key(struct wiphy *w, struct net_device *d,
				  int link, u8 index, bool unicast, bool multicast)
{
	return link > 0 ? -EOPNOTSUPP :
		mtk_cfg_set_default_key(w, d, index, unicast, multicast);
}

static int yunluo_get_station(struct wiphy *w, struct wireless_dev *d,
			      const u8 *mac, struct station_info *info)
{
	return d->netdev ? mtk_cfg_get_station(w, d->netdev, mac, info) : -EOPNOTSUPP;
}

#if CFG_SUPPORT_TDLS
static int yunluo_change_station(struct wiphy *w, struct wireless_dev *d,
				 const u8 *mac, struct station_parameters *params)
{
	return d->netdev ? mtk_cfg_change_station(w, d->netdev, mac, params) : -EOPNOTSUPP;
}

static int yunluo_add_station(struct wiphy *w, struct wireless_dev *d,
			      const u8 *mac, struct station_parameters *params)
{
	return d->netdev ? mtk_cfg_add_station(w, d->netdev, mac, params) : -EOPNOTSUPP;
}

static int yunluo_tdls_mgmt(struct wiphy *w, struct net_device *d, const u8 *peer,
			    int link, u8 action, u8 token, u16 status, u32 caps,
			    bool initiator, const u8 *buf, size_t len)
{
	return link > 0 ? -EOPNOTSUPP :
		mtk_cfg_tdls_mgmt(w, d, peer, action, token, status, caps, initiator, buf, len);
}
#endif

static int yunluo_del_station(struct wiphy *w, struct wireless_dev *d,
			      struct station_del_parameters *params)
{
	return d->netdev ? mtk_cfg_del_station(w, d->netdev, params) : -EOPNOTSUPP;
}

static int yunluo_remain_on_channel(struct wiphy *w, struct wireless_dev *d,
				    struct ieee80211_channel *ch, unsigned int duration,
				    u64 cookie, const u8 *addr)
{
	if (addr && !ether_addr_equal(addr, wdev_address(d)))
		return -EOPNOTSUPP;
	return mtk_cfg_remain_on_channel(w, d, ch, duration, &cookie);
}

static int yunluo_mgmt_tx(struct wiphy *w, struct wireless_dev *d,
			  struct cfg80211_mgmt_tx_params *params, u64 cookie)
{
	return mtk_cfg_mgmt_tx(w, d, params, &cookie);
}

#if CFG_SUPPORT_DFS_MASTER
static int yunluo_start_radar_detection(struct wiphy *w, struct net_device *d,
					struct cfg80211_chan_def *ch, u32 ms, int link)
{
	return link > 0 ? -EOPNOTSUPP : mtk_cfg_start_radar_detection(w, d, ch, ms);
}
#endif

#if CFG_ENABLE_WIFI_DIRECT_CFG_80211
static int yunluo_change_beacon(struct wiphy *w, struct net_device *d,
				struct cfg80211_ap_update *ap)
{
	return mtk_cfg_change_beacon(w, d, &ap->beacon);
}

static int yunluo_stop_ap(struct wiphy *w, struct net_device *d, unsigned int link)
{
	return link ? -EOPNOTSUPP : mtk_cfg_stop_ap(w, d);
}

static int yunluo_set_wiphy_params(struct wiphy *w, int radio, u32 changed)
{
	return radio > 0 ? -EOPNOTSUPP : mtk_cfg_set_wiphy_params(w, changed);
}

static int yunluo_set_bitrate_mask(struct wiphy *w, struct net_device *d,
				   unsigned int link, const u8 *peer,
				   const struct cfg80211_bitrate_mask *mask)
{
	return link ? -EOPNOTSUPP : mtk_cfg_set_bitrate_mask(w, d, peer, mask);
}

static int yunluo_set_txpower(struct wiphy *w, struct wireless_dev *d, int radio,
			      enum nl80211_tx_power_setting type, int power)
{
	return radio > 0 ? -EOPNOTSUPP : mtk_cfg_set_txpower(w, d, type, power);
}

static int yunluo_get_txpower(struct wiphy *w, struct wireless_dev *d, int radio,
			      unsigned int link, int *power)
{
	return radio > 0 || link ? -EOPNOTSUPP : mtk_cfg_get_txpower(w, d, power);
}
#endif
