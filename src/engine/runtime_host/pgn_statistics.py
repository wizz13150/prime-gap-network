"""Complete range statistics, independent of the bounded Best/Recent views."""


def statistics_state(value):
    """Copy bounded scalar aggregates only; never query all gaps per frame."""
    return {key: value.get(key) for key in
            ("count_total", "threshold_counts", "merit_band_counts", "at_or_above_target", "statistics_target", "rosette_counts")}
